#include "../FLuaActorHandle.h"
#include "../LuaInclude.h"
#include "../../World/UWorld.h"
#include "../../Render/RenderingThread.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <cwctype>

namespace {
struct Context { std::uint64_t world; std::filesystem::path root; std::string scratch; };
std::unordered_map<std::uint64_t,Context>& Contexts() { static auto* values=new std::unordered_map<std::uint64_t,Context>; return *values; }
template<int (*Fn)(lua_State*)> int Protected(lua_State* s) { char message[1024]={}; try { return Fn(s); } catch(const std::exception& e) { std::snprintf(message,sizeof(message),"%s",e.what()); } catch(...) { std::snprintf(message,sizeof(message),"unknown game service error"); } return luaL_error(s,"%s",message); }
Context& Get(lua_State* s) { if(!IsInGameThread()) throw std::runtime_error("game services require the game thread"); const auto id=static_cast<std::uint64_t>(lua_tointeger(s,lua_upvalueindex(1))); auto it=Contexts().find(id); if(it==Contexts().end() || !FindLuaWorld(it->second.world)) throw std::runtime_error("script world has ended"); return it->second; }
bool Within(const std::filesystem::path& child,const std::filesystem::path& root) { auto it=child.begin(); for(const auto& p:root) { if(it==child.end() || *it!=p) return false; ++it; } return it!=child.end(); }
std::filesystem::path LevelPath(const Context& ctx,const char* text) {
    auto rel=std::filesystem::u8path(text); if(rel.empty() || rel.has_root_path()) throw std::invalid_argument("level path must be beneath Content");
    for(const auto& part:rel) if(part=="..") throw std::invalid_argument("level path traversal forbidden");
    if(*rel.begin()!="Content" || rel.extension()!=".world") throw std::invalid_argument("level must be a Content .world file");
    const auto content=std::filesystem::canonical(ctx.root/"Content"), target=std::filesystem::canonical(ctx.root/rel);
    if(!Within(content,std::filesystem::canonical(ctx.root)) || !Within(target,content) || !std::filesystem::is_regular_file(target)) throw std::invalid_argument("level path escapes Content");
    return target;
}
int LoadLevel(lua_State* s) { auto& ctx=Get(s); const char* text=luaL_checkstring(s,1); auto path=LevelPath(ctx,text); FindLuaWorld(ctx.world)->QueueLuaLevel(std::move(path),std::filesystem::canonical(ctx.root)); return 0; }
std::string Hex(const std::string& value) { static const char* digits="0123456789abcdef"; std::string out; out.reserve(value.size()*2); for(unsigned char c:value) { out+=digits[c>>4]; out+=digits[c&15]; } return out; }
std::string Unhex(const std::string& value) { if(value.size()%2) throw std::runtime_error("invalid save data"); auto digit=[](char c)->int { if(c>='0'&&c<='9') return c-'0'; if(c>='a'&&c<='f') return c-'a'+10; return -1; }; std::string out; out.reserve(value.size()/2); for(size_t i=0;i<value.size();i+=2) { int a=digit(value[i]), b=digit(value[i+1]); if(a<0||b<0) throw std::runtime_error("invalid save data"); out+=static_cast<char>((a<<4)|b); } return out; }
struct Value { char type='s'; std::string text; };
using Values=std::map<std::string,Value>;
std::filesystem::path SavePath(const Context& ctx,bool create) {
    auto dir=ctx.root/"Saved"; std::error_code ec; if(create) std::filesystem::create_directories(dir,ec); if(ec) throw std::runtime_error("cannot create save directory");
    if(std::filesystem::exists(dir)) { if(!Within(std::filesystem::canonical(dir),std::filesystem::canonical(ctx.root))) throw std::runtime_error("save directory escapes project"); }
    return dir/"LuaSave.dat";
}
constexpr std::uintmax_t SaveLimit=262144;
struct SaveMutationLock {
    HANDLE mutex=nullptr; bool acquired=false;
    explicit SaveMutationLock(const Context& ctx, bool create=true) {
        std::error_code ec;
        auto path=(std::filesystem::weakly_canonical(SavePath(ctx,create).parent_path(),ec)/"LuaSave.dat").wstring();
        if(ec) throw std::runtime_error("cannot resolve save lock path");
        std::uint64_t hash=14695981039346656037ull;
        for(wchar_t c:path) { hash^=static_cast<std::uint64_t>(std::towlower(c)); hash*=1099511628211ull; }
        const auto name=L"Global\\GameEngineLuaSave-"+std::to_wstring(hash);
        mutex=CreateMutexW(nullptr,FALSE,name.c_str());
        if(!mutex) throw std::runtime_error("cannot create save mutex");
        const auto result=WaitForSingleObject(mutex,INFINITE);
        acquired=result==WAIT_OBJECT_0 || result==WAIT_ABANDONED;
        if(!acquired) { CloseHandle(mutex); mutex=nullptr; throw std::runtime_error("cannot acquire save mutex"); }
    }
    ~SaveMutationLock() { if(acquired) ReleaseMutex(mutex); if(mutex) CloseHandle(mutex); }
};
void WarnCorrupt(const std::filesystem::path& path) {
    static std::unordered_set<std::string> warned;
    if(warned.insert(path.generic_u8string()).second) std::fprintf(stderr,"[Lua Save] ignored corrupt data in %s\n",path.generic_u8string().c_str());
}
Values Read(const Context& ctx) {
    Values result; const auto path=SavePath(ctx,false); std::error_code ec; if(!std::filesystem::exists(path,ec)) { if(ec) throw std::runtime_error("cannot inspect save file"); return result; }
    if(!Within(std::filesystem::canonical(path),std::filesystem::canonical(ctx.root/"Saved"))) throw std::runtime_error("save file escapes project");
    if(std::filesystem::file_size(path)>SaveLimit) throw std::runtime_error("save file too large");
    std::ifstream input(path,std::ios::binary); if(!input) throw std::runtime_error("cannot read save file"); std::string line;
    if(!std::getline(input,line)) { WarnCorrupt(path); return result; }
    if(line!="LuaSave1") WarnCorrupt(path);
    while(std::getline(input,line)) {
        try {
            const auto a=line.find('\t'), b=a==std::string::npos?a:line.find('\t',a+1);
            if(a==std::string::npos || b!=a+2) throw std::runtime_error("invalid line");
            auto key=Unhex(line.substr(0,a)); char type=line[a+1]; auto value=line.substr(b+1);
            if(key.empty()||key.size()>128 || (type!='s'&&type!='n'&&type!='b'&&type!='i')) throw std::runtime_error("invalid line");
            if(type=='s') { if(Unhex(value).size()>4096) throw std::runtime_error("invalid string"); }
            else if(type=='b') { if(value!="0"&&value!="1") throw std::runtime_error("invalid bool"); }
            else { size_t used=0; if(type=='i') std::stoll(value,&used); else { double v=std::stod(value,&used); if(!std::isfinite(v)) throw std::runtime_error("invalid number"); } if(used!=value.size()) throw std::runtime_error("invalid number"); }
            if(result.size()>=1024 && result.find(key)==result.end()) throw std::runtime_error("too many keys");
            result[std::move(key)]={type,std::move(value)};
        } catch(const std::exception&) { WarnCorrupt(path); }
    }
    if(input.bad()) throw std::runtime_error("cannot read save file"); return result;
}
void Write(const Context& ctx,const Values& values) {
    std::ostringstream output; output << "LuaSave1\n"; for(const auto& item:values) output << Hex(item.first) << '\t' << item.second.type << '\t' << item.second.text << '\n';
    const auto data=output.str(); if(data.size()>SaveLimit) throw std::runtime_error("save file exceeds 256 KB limit");
    const auto path=SavePath(ctx,true); static std::atomic<unsigned> next{1}; const auto temp=path.parent_path()/(L"LuaSave.tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(next++));
    { std::ofstream out(temp,std::ios::binary|std::ios::trunc); out.write(data.data(),static_cast<std::streamsize>(data.size())); out.close(); if(!out) { std::error_code ec; std::filesystem::remove(temp,ec); throw std::runtime_error("cannot write save file"); } }
    if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) { const auto error=GetLastError(); std::error_code ec; std::filesystem::remove(temp,ec); throw std::system_error(static_cast<int>(error),std::system_category(),"cannot replace save file"); }
}
int SaveSet(lua_State* s) {
    auto& ctx=Get(s); size_t keySize=0; const char* key=luaL_checklstring(s,1,&keySize); if(!keySize || keySize>128) throw std::invalid_argument("save key length must be 1..128 bytes");
    const int type=lua_type(s,2); if(type!=LUA_TSTRING && type!=LUA_TNUMBER && type!=LUA_TBOOLEAN) throw std::invalid_argument("save value must be string, number, or boolean");
    size_t length=0; const char* text=type==LUA_TSTRING?lua_tolstring(s,2,&length):nullptr; const double number=type==LUA_TNUMBER?lua_tonumber(s,2):0; const bool boolean=type==LUA_TBOOLEAN && lua_toboolean(s,2);
    if(length>4096 || (type==LUA_TNUMBER && !std::isfinite(number))) throw std::invalid_argument("invalid save value");
    SaveMutationLock lock(ctx); auto values=Read(ctx); Value value;
    if(type==LUA_TSTRING) { value.type='s'; value.text=Hex(std::string(text,length)); }
    else if(type==LUA_TBOOLEAN) { value.type='b'; value.text=boolean?"1":"0"; }
    else if(lua_isinteger(s,2)) { value.type='i'; value.text=std::to_string(lua_tointeger(s,2)); }
    else { value.type='n'; std::ostringstream out; out<<std::setprecision(17)<<number; value.text=out.str(); }
    values[std::string(key,keySize)]=std::move(value); if(values.size()>1024) throw std::runtime_error("too many save keys"); Write(ctx,values); return 0;
}
int SaveGet(lua_State* s) {
    auto& ctx=Get(s); size_t size=0; const char* key=luaL_checklstring(s,1,&size); if(!size || size>128) throw std::invalid_argument("invalid save key");
    char type=0; double number=0; lua_Integer integer=0; bool boolean=false;
    { SaveMutationLock lock(ctx,false); const auto values=Read(ctx); const auto found=values.find(std::string(key,size)); if(found!=values.end()) { type=found->second.type; if(type=='s') ctx.scratch=Unhex(found->second.text); else if(type=='b') boolean=found->second.text=="1"; else if(type=='i') integer=static_cast<lua_Integer>(std::stoll(found->second.text)); else number=std::stod(found->second.text); } }
    if(type=='s') lua_pushlstring(s,ctx.scratch.data(),ctx.scratch.size()); else if(type=='b') lua_pushboolean(s,boolean); else if(type=='i') lua_pushinteger(s,integer); else if(type=='n') lua_pushnumber(s,number); else lua_pushnil(s); return 1;
}
int SaveDelete(lua_State* s) { auto& ctx=Get(s); size_t size=0; const char* key=luaL_checklstring(s,1,&size); if(!size || size>128) throw std::invalid_argument("invalid save key"); SaveMutationLock lock(ctx); auto values=Read(ctx); values.erase(std::string(key,size)); Write(ctx,values); return 0; }
int SaveClear(lua_State* s) { auto& ctx=Get(s); SaveMutationLock lock(ctx); Write(ctx,{}); return 0; }
void Function(lua_State* s,std::uint64_t id,const char* name,lua_CFunction fn) { lua_pushinteger(s,static_cast<lua_Integer>(id)); lua_pushcclosure(s,fn,1); lua_setfield(s,-2,name); }
}
void PushLuaGameBindings(lua_State* s,std::uint64_t world,std::uint64_t id,const std::filesystem::path& root) {
    Contexts().emplace(id,Context{world,root,{}}); const int env=lua_absindex(s,-1);
    lua_newtable(s); Function(s,id,"LoadLevel",Protected<LoadLevel>); lua_setfield(s,env,"Game");
    lua_newtable(s); Function(s,id,"Set",Protected<SaveSet>); Function(s,id,"Get",Protected<SaveGet>); Function(s,id,"Delete",Protected<SaveDelete>); Function(s,id,"Clear",Protected<SaveClear>); lua_setfield(s,env,"Save");
}
void RemoveLuaGameBindings(std::uint64_t id) noexcept { Contexts().erase(id); }
