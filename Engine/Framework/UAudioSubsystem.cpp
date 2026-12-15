#include "UAudioSubsystem.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xaudio2.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "xaudio2.lib")
#pragma comment(lib, "ole32.lib")

namespace {
struct FileHandle {
    HANDLE value;
    explicit FileHandle(HANDLE h) : value(h) { if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open audio file"); }
    ~FileHandle() { CloseHandle(value); }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
};
std::filesystem::path FinalPath(HANDLE h) {
    DWORD size=GetFinalPathNameByHandleW(h,nullptr,0,FILE_NAME_NORMALIZED);
    if (!size) throw std::runtime_error("cannot resolve audio path");
    std::wstring value(size,L'\0'); DWORD written=GetFinalPathNameByHandleW(h,value.data(),size,FILE_NAME_NORMALIZED);
    if (!written || written>=size) throw std::runtime_error("cannot resolve audio path");
    value.resize(written);
    if (value.compare(0,8,L"\\\\?\\UNC\\")==0) value.replace(0,8,L"\\\\");
    else if (value.compare(0,4,L"\\\\?\\")==0) value.erase(0,4);
    return std::filesystem::path(value).lexically_normal();
}
bool Within(const std::filesystem::path& child,const std::filesystem::path& parent) {
    auto part=child.begin();
    for (const auto& expected : parent) { if (part==child.end() || *part!=expected) return false; ++part; }
    return part!=child.end();
}
std::uint16_t U16(const std::vector<std::uint8_t>& b,size_t i) { return static_cast<std::uint16_t>(b[i] | (static_cast<unsigned>(b[i+1])<<8)); }
std::uint32_t U32(const std::vector<std::uint8_t>& b,size_t i) { return static_cast<std::uint32_t>(U16(b,i)) | (static_cast<std::uint32_t>(U16(b,i+2))<<16); }
bool Tag(const std::vector<std::uint8_t>& b,size_t i,const char* text) { return std::equal(text,text+4,b.begin()+i); }
struct Wave { WAVEFORMATEX format{}; std::vector<std::uint8_t> pcm; };
struct WaveCache { std::filesystem::path finalPath; FILETIME modified{}; std::uint64_t size=0; Wave wave; };
Wave LoadWave(const std::filesystem::path& root, std::filesystem::path path, WaveCache& cache) {
    auto text=path.generic_u8string(); std::replace(text.begin(),text.end(),'\\','/');
    if (text.empty() || text.find(':')!=std::string::npos || text.find('\0')!=std::string::npos || path.has_root_path()) throw std::invalid_argument("audio path must be beneath Content");
    path=std::filesystem::u8path(text);
    for (const auto& part : path) if (part=="..") throw std::invalid_argument("audio path traversal is forbidden");
    if (path.begin()==path.end() || *path.begin()!="Content") path=std::filesystem::path("Content")/path;
    FileHandle project(CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    FileHandle content(CreateFileW((root/L"Content").c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    FileHandle source(CreateFileW((root/path).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    const auto contentPath=FinalPath(content.value);
    const auto finalPath=FinalPath(source.value);
    if (!Within(contentPath,FinalPath(project.value)) || !Within(finalPath,contentPath)) throw std::runtime_error("audio path escapes Content");
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(source.value)!=FILE_TYPE_DISK || !GetFileInformationByHandle(source.value,&info) || (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) throw std::runtime_error("audio path is not a file");
    LARGE_INTEGER size{}; if (!GetFileSizeEx(source.value,&size) || size.QuadPart<12 || size.QuadPart>64*1024*1024) throw std::runtime_error("invalid WAV size");
    if(cache.finalPath==finalPath && cache.size==static_cast<std::uint64_t>(size.QuadPart) && CompareFileTime(&cache.modified,&info.ftLastWriteTime)==0) return cache.wave;
    std::vector<std::uint8_t> data(static_cast<size_t>(size.QuadPart));
    for (size_t offset=0; offset<data.size();) {
        DWORD read=0;
        if (!ReadFile(source.value,data.data()+offset,static_cast<DWORD>(data.size()-offset),&read,nullptr) || !read) throw std::runtime_error("cannot read WAV");
        offset+=read;
    }
    if (!Tag(data,0,"RIFF") || !Tag(data,8,"WAVE") || U32(data,4)+8ull>data.size()) throw std::runtime_error("invalid WAV header");
    const size_t end=static_cast<size_t>(U32(data,4))+8; bool formatFound=false,dataFound=false; Wave wave;
    for (size_t p=12; p+8<=end;) {
        const auto length=U32(data,p+4); const size_t begin=p+8;
        if (length>end-begin) throw std::runtime_error("invalid WAV chunk");
        if (Tag(data,p,"fmt ")) {
            if (length<16 || U16(data,begin+14)!=16) throw std::runtime_error("WAV must be PCM 16-bit");
            const auto format=U16(data,begin);
            if(format==WAVE_FORMAT_EXTENSIBLE) {
                static const std::uint8_t pcmGuid[16]={1,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};
                if(length<40 || U16(data,begin+16)<22 || U16(data,begin+18)!=16 || !std::equal(pcmGuid,pcmGuid+16,data.begin()+begin+24)) throw std::runtime_error("WAV must be PCM 16-bit");
            } else if(format!=WAVE_FORMAT_PCM) throw std::runtime_error("WAV must be PCM 16-bit");
            auto& f=wave.format; f.wFormatTag=WAVE_FORMAT_PCM; f.nChannels=U16(data,begin+2); f.nSamplesPerSec=U32(data,begin+4);
            f.nAvgBytesPerSec=U32(data,begin+8); f.nBlockAlign=U16(data,begin+12); f.wBitsPerSample=16; f.cbSize=0;
            if ((f.nChannels!=1 && f.nChannels!=2) || f.nSamplesPerSec<8000 || f.nSamplesPerSec>192000 || f.nBlockAlign!=f.nChannels*2 || f.nAvgBytesPerSec!=f.nSamplesPerSec*f.nBlockAlign) throw std::runtime_error("invalid WAV format");
            formatFound=true;
        } else if (Tag(data,p,"data") && !dataFound) { wave.pcm.assign(data.begin()+begin,data.begin()+begin+length); dataFound=true; }
        const size_t advance=static_cast<size_t>(length)+(length&1u);
        if (advance>end-begin) { if(length==end-begin && (length&1u)) { p=end; continue; } throw std::runtime_error("invalid WAV chunk padding"); }
        p=begin+advance;
    }
    if (!formatFound || !dataFound || wave.pcm.empty() || wave.pcm.size()%wave.format.nBlockAlign) throw std::runtime_error("invalid WAV data");
    cache.finalPath=finalPath; cache.modified=info.ftLastWriteTime; cache.size=static_cast<std::uint64_t>(size.QuadPart); cache.wave=wave;
    return wave;
}
void CheckVolume(float value) { if (!std::isfinite(value) || value<0.f || value>1.f) throw std::invalid_argument("volume must be between 0 and 1"); }
}

struct UAudioSubsystem::FImpl {
    struct Voice { IXAudio2SourceVoice* source=nullptr; std::vector<std::uint8_t> pcm; std::uint64_t world=0; ~Voice() { if (source) source->DestroyVoice(); } };
    IXAudio2* engine=nullptr; IXAudio2MasteringVoice* master=nullptr;
    bool initialized=false, comInitialized=false, warned=false, headless=false, shutDown=false;
    WaveCache cache;
    std::filesystem::path root="."; std::uint64_t next=1;
    std::unordered_map<std::uint64_t,std::unique_ptr<Voice>> voices;
};
UAudioSubsystem::UAudioSubsystem() : impl_(std::make_unique<FImpl>()) {}
UAudioSubsystem::~UAudioSubsystem() { Shutdown(); }
void UAudioSubsystem::SetProjectRoot(const std::filesystem::path& root) { impl_->root=std::filesystem::canonical(root); }
void UAudioSubsystem::SetHeadless(bool value) { if (impl_->initialized) throw std::logic_error("cannot change audio mode after initialization"); impl_->headless=value; }
void UAudioSubsystem::Init() {
    if (impl_->initialized) return;
    impl_->initialized=true; impl_->shutDown=false;
    if (impl_->headless) {
        if (!impl_->warned) { std::fprintf(stderr,"[Audio] Headless mode; playback is disabled.\n"); impl_->warned=true; }
        return;
    }
    const HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    impl_->comInitialized=SUCCEEDED(com);
    if ((SUCCEEDED(com) || com==RPC_E_CHANGED_MODE) && SUCCEEDED(XAudio2Create(&impl_->engine,0,XAUDIO2_DEFAULT_PROCESSOR)) &&
        SUCCEEDED(impl_->engine->CreateMasteringVoice(&impl_->master))) return;
    if (impl_->engine) { impl_->engine->Release(); impl_->engine=nullptr; }
    if (!impl_->warned) { std::fprintf(stderr,"[Audio] No audio device; playback is disabled.\n"); impl_->warned=true; }
}
bool UAudioSubsystem::HasDevice() const noexcept { return impl_->master!=nullptr; }
size_t UAudioSubsystem::ActiveVoiceCount() const noexcept { return impl_->voices.size(); }
std::uint64_t UAudioSubsystem::Play(const std::filesystem::path& path,float volume,std::uint64_t world) {
    CheckVolume(volume); const auto id=impl_->next++; if(impl_->shutDown) return id;
    auto wave=LoadWave(impl_->root,path,impl_->cache); if (!impl_->initialized) Init();
    if (!impl_->master) return id;
    auto voice=std::make_unique<FImpl::Voice>(); voice->pcm=std::move(wave.pcm); voice->world=world;
    const HRESULT result=impl_->engine->CreateSourceVoice(&voice->source,&wave.format);
    if (FAILED(result)) { voice.reset(); HandleVoiceCreationFailure(result); return id; }
    XAUDIO2_BUFFER buffer{}; buffer.AudioBytes=static_cast<UINT32>(voice->pcm.size()); buffer.pAudioData=voice->pcm.data(); buffer.Flags=XAUDIO2_END_OF_STREAM;
    if (FAILED(voice->source->SetVolume(volume)) || FAILED(voice->source->SubmitSourceBuffer(&buffer)) || FAILED(voice->source->Start())) {
        throw std::runtime_error("cannot start audio playback");
    }
    impl_->voices.emplace(id,std::move(voice));
    return id;
}
void UAudioSubsystem::HandleVoiceCreationFailure(long result) {
    if(result!=XAUDIO2_E_DEVICE_INVALIDATED) throw std::runtime_error("cannot create audio voice");
    impl_->voices.clear(); if(impl_->master) { impl_->master->DestroyVoice(); impl_->master=nullptr; }
    if(impl_->engine) { impl_->engine->Release(); impl_->engine=nullptr; }
    if(!impl_->warned) { std::fprintf(stderr,"[Audio] Device unavailable; playback is disabled.\n"); impl_->warned=true; }
}
void UAudioSubsystem::Stop(std::uint64_t handle) noexcept {
    const auto found=impl_->voices.find(handle); if (found==impl_->voices.end()) return;
    found->second->source->Stop(); impl_->voices.erase(found);
}
void UAudioSubsystem::SetVolume(std::uint64_t handle,float volume) {
    CheckVolume(volume); const auto found=impl_->voices.find(handle); if (found==impl_->voices.end()) return;
    if (FAILED(found->second->source->SetVolume(volume))) throw std::runtime_error("cannot set audio volume");
}
void UAudioSubsystem::StopWorld(std::uint64_t world) noexcept {
    for (auto it=impl_->voices.begin(); it!=impl_->voices.end();) {
        if (it->second->world==world) { it->second->source->Stop(); it=impl_->voices.erase(it); }
        else ++it;
    }
}
void UAudioSubsystem::Tick(float) {
    for (auto it=impl_->voices.begin(); it!=impl_->voices.end();) {
        XAUDIO2_VOICE_STATE state{}; it->second->source->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (!state.BuffersQueued) it=impl_->voices.erase(it); else ++it;
    }
}
void UAudioSubsystem::Shutdown() {
    for (auto& entry : impl_->voices) entry.second->source->Stop();
    impl_->voices.clear();
    if (impl_->master) { impl_->master->DestroyVoice(); impl_->master=nullptr; }
    if (impl_->engine) { impl_->engine->Release(); impl_->engine=nullptr; }
    if (impl_->comInitialized) { CoUninitialize(); impl_->comInitialized=false; }
    impl_->initialized=false; impl_->shutDown=true; impl_->cache=WaveCache{};
}
