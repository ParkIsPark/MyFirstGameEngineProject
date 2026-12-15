#include "UImage.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdexcept>
void UImage::SetContainedSource(const std::filesystem::path& root, const std::string& name) {
    namespace fs=std::filesystem;
    auto relative=fs::u8path(name); if(relative.empty() || relative.has_root_path() || name.find(':')!=std::string::npos || name.find('\0')!=std::string::npos) throw std::runtime_error("image path must be beneath Content");
    for(const auto& part:relative) if(part=="..") throw std::runtime_error("image path traversal forbidden");
    if(*relative.begin()!="Content") relative=fs::path("Content")/relative;
    struct Handle { HANDLE value; ~Handle(){if(value!=INVALID_HANDLE_VALUE) CloseHandle(value);} };
    auto open=[](const fs::path& p,DWORD access,DWORD flags) { return CreateFileW(p.c_str(),access,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,flags,nullptr); };
    Handle project{open(root,FILE_READ_ATTRIBUTES,FILE_FLAG_BACKUP_SEMANTICS)}, content{open(root/"Content",FILE_READ_ATTRIBUTES,FILE_FLAG_BACKUP_SEMANTICS)}, source{open(root/relative,GENERIC_READ,FILE_FLAG_SEQUENTIAL_SCAN)};
    if(project.value==INVALID_HANDLE_VALUE || content.value==INVALID_HANDLE_VALUE || source.value==INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open image");
    auto finalPath=[](HANDLE h) { DWORD n=GetFinalPathNameByHandleW(h,nullptr,0,FILE_NAME_NORMALIZED); if(!n) throw std::runtime_error("cannot resolve image path"); std::wstring s(n,L'\0'); DWORD used=GetFinalPathNameByHandleW(h,s.data(),n,FILE_NAME_NORMALIZED); if(!used || used>=n) throw std::runtime_error("cannot resolve image path"); s.resize(used); if(s.compare(0,8,L"\\\\?\\UNC\\")==0) s.replace(0,8,L"\\\\"); else if(s.compare(0,4,L"\\\\?\\")==0) s.erase(0,4); return fs::path(s).lexically_normal(); };
    auto within=[](const fs::path& child,const fs::path& parent) { auto i=child.begin(); for(const auto& part:parent) { if(i==child.end() || *i!=part) return false; ++i; } return i!=child.end(); };
    const auto projectPath=finalPath(project.value), contentPath=finalPath(content.value), sourcePath=finalPath(source.value);
    if(projectPath!=root.lexically_normal() || !within(contentPath,projectPath) || !within(sourcePath,contentPath)) throw std::runtime_error("image path escapes Content");
    BY_HANDLE_FILE_INFORMATION info{}; LARGE_INTEGER size{};
    if(GetFileType(source.value)!=FILE_TYPE_DISK || !GetFileInformationByHandle(source.value,&info) || (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || !GetFileSizeEx(source.value,&size) || size.QuadPart<=0 || size.QuadPart>64*1024*1024) throw std::runtime_error("invalid image file");
    std::vector<uint8_t> bytes(static_cast<size_t>(size.QuadPart));
    for(size_t offset=0;offset<bytes.size();) { DWORD read=0; if(!ReadFile(source.value,bytes.data()+offset,static_cast<DWORD>(bytes.size()-offset),&read,nullptr) || !read) throw std::runtime_error("cannot read image"); offset+=read; }
    containedBytes_=std::move(bytes); containedId_=0; containedAttempted_=false; contained_=true;
}
void UImage::Paint(FWidgetDrawList& l) const { if(contained_ && !containedAttempted_) { containedAttempted_=true; containedId_=cache_.AcquireBytes(containedBytes_); } const auto id=contained_?containedId_:cache_.Acquire(path); if(!id || !cache_.Bind(l,id)) return; FWidgetDrawElement e; e.kind=FWidgetDrawElement::Image; e.pos=geometry_.pos; e.size=geometry_.size; e.color=color; e.texture=id; e.uv={0,0,1,1}; l.elements.push_back(e); }
