#include "FLuaProperties.h"
#include "FLuaSol.h"
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
std::string Hex(const std::string& input) { static const char* d="0123456789abcdef"; std::string result; result.reserve(input.size()*2); for(unsigned char c:input) { result+=d[c>>4]; result+=d[c&15]; } return result; }
std::string Unhex(const std::string& input) { if(input.size()%2) throw std::runtime_error("invalid script properties"); auto d=[](char c)->int { if(c>='0'&&c<='9') return c-'0'; if(c>='a'&&c<='f') return c-'a'+10; return -1; }; std::string result; result.reserve(input.size()/2); for(size_t i=0;i<input.size();i+=2) { int a=d(input[i]),b=d(input[i+1]); if(a<0||b<0) throw std::runtime_error("invalid script properties"); result+=static_cast<char>((a<<4)|b); } return result; }
bool Finite(const glm::vec3& v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
bool Finite(const glm::vec4& v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z)&&std::isfinite(v.w); }
void ValidateName(std::string_view key) {
    if (key.empty() || key.size()>128 || key.find('\0')!=std::string_view::npos) throw std::runtime_error("invalid property name");
    if(key=="Actor" || key=="Properties" || key=="BeginPlay" || key=="Tick" || key=="EndPlay" || key=="OnHit" || key=="Initialize" || key=="Deinitialize" || key=="OnStart" || key=="OnLevelLoaded" || key=="OnActorSpawned" || key=="OnActorDestroyed") throw std::runtime_error("property name is reserved");
}
void ValidateValue(const FLuaPropertyValue& value) {
    if (value.index()==0 && !std::isfinite(std::get<double>(value))) throw std::runtime_error("property number must be finite");
    if (value.index()==2 && std::get<std::string>(value).size()>4096) throw std::runtime_error("property string too long");
    if (value.index()==3 && !Finite(std::get<glm::vec3>(value))) throw std::runtime_error("property Vec3 must be finite");
    if (value.index()==4 && !Finite(std::get<glm::vec4>(value))) throw std::runtime_error("property Color must be finite");
}
}
bool LuaPropertyTypesMatch(const FLuaPropertyValue& a,const FLuaPropertyValue& b) noexcept {
    if(a.index()==b.index()) return true;
    if(a.index()==5 && b.index()==0) return true;
    if(a.index()==0 && b.index()==5) {
        const auto value=std::get<double>(a);
        return std::isfinite(value) && std::trunc(value)==value && value>=-9223372036854775808.0 && value<9223372036854775808.0;
    }
    return false;
}
void ReadLuaProperties(lua_State* s,int module,FLuaProperties& out) {
    module=lua_absindex(s,module); lua_pushliteral(s,"Properties"); lua_rawget(s,module);
    if(lua_isnil(s,-1)) { lua_pop(s,1); return; }
    if(!lua_istable(s,-1)) throw std::runtime_error("Properties must be a table");
    const int table=lua_gettop(s); lua_pushnil(s);
    while(lua_next(s,table)) {
        if(lua_type(s,-2)!=LUA_TSTRING) throw std::runtime_error("property names must be strings");
        size_t size=0; const char* name=lua_tolstring(s,-2,&size); if(!size || size>128 || out.size()>=LuaPropertyMaxEntries) throw std::runtime_error("invalid property name or count");
        const std::string_view key(name,size);
        ValidateName(key);
        lua_pushvalue(s,-2); lua_rawget(s,module); const bool occupied=!lua_isnil(s,-1); lua_pop(s,1);
        if(occupied) throw std::runtime_error("property name conflicts with a module member");
        const int type=lua_type(s,-1);
        if(type==LUA_TNUMBER) { double v=lua_tonumber(s,-1); if(!std::isfinite(v)) throw std::runtime_error("property number must be finite"); out.emplace(std::string(name,size),v); }
        else if(type==LUA_TBOOLEAN) out.emplace(std::string(name,size),lua_toboolean(s,-1)!=0);
        else if(type==LUA_TSTRING) { size_t n=0; const char* v=lua_tolstring(s,-1,&n); if(n>4096) throw std::runtime_error("property string too long"); out.emplace(std::string(name,size),std::string(v,n)); }
        else if(type==LUA_TTABLE) {
            lua_getfield(s,-1,"Type"); const char* declared=lua_type(s,-1)==LUA_TSTRING?lua_tostring(s,-1):nullptr;
            const bool integer=declared && std::string_view(declared)=="int"; lua_pop(s,1);
            lua_getfield(s,-1,"Default");
            if(!integer || !lua_isinteger(s,-1)) throw std::runtime_error("property declaration must be {Type='int', Default=integer literal}");
            const auto value=lua_tointeger(s,-1); lua_pop(s,1);
            out.emplace(std::string(name,size),static_cast<std::int64_t>(value));
        }
        else if(type==LUA_TUSERDATA) {
            if(auto v=sol::stack::check_get<glm::vec3>(s,-1)) { if(!Finite(*v)) throw std::runtime_error("property Vec3 must be finite"); out.emplace(std::string(name,size),*v); }
            else if(auto v=sol::stack::check_get<glm::vec4>(s,-1)) { if(!Finite(*v)) throw std::runtime_error("property Color must be finite"); out.emplace(std::string(name,size),*v); }
            else throw std::runtime_error("unsupported property userdata");
        } else throw std::runtime_error("unsupported property value");
        lua_pop(s,1);
    }
    lua_pop(s,1);
    (void)EncodeLuaProperties(out);
}
void ApplyLuaProperties(lua_State* s,int self,const FLuaProperties& defaults,const FLuaProperties& overrides) {
    self=lua_absindex(s,self);
    for(const auto& entry:defaults) {
        const auto found=overrides.find(entry.first); const auto& value=found!=overrides.end() && LuaPropertyTypesMatch(found->second,entry.second)?found->second:entry.second;
        lua_pushlstring(s,entry.first.data(),entry.first.size());
        if(entry.second.index()==5 && value.index()==0) { lua_pushinteger(s,static_cast<lua_Integer>(std::get<double>(value))); lua_rawset(s,self); continue; }
        if(entry.second.index()==0 && value.index()==5) { lua_pushnumber(s,static_cast<lua_Number>(std::get<std::int64_t>(value))); lua_rawset(s,self); continue; }
        switch(value.index()) {
        case 0: lua_pushnumber(s,std::get<double>(value)); break;
        case 1: lua_pushboolean(s,std::get<bool>(value)); break;
        case 2: { const auto& text=std::get<std::string>(value); lua_pushlstring(s,text.data(),text.size()); break; }
        case 3: sol::stack::push(s,std::get<glm::vec3>(value)); break;
        case 4: sol::stack::push(s,std::get<glm::vec4>(value)); break;
        case 5: lua_pushinteger(s,static_cast<lua_Integer>(std::get<std::int64_t>(value))); break;
        }
        lua_rawset(s,self);
    }
}
std::string EncodeLuaProperties(const FLuaProperties& values) {
    if (values.size()>LuaPropertyMaxEntries) throw std::runtime_error("script properties exceed the 256-entry limit");
    std::string result="v1;";
    for(const auto& entry:values) {
        ValidateName(entry.first); ValidateValue(entry.second);
        std::ostringstream out; out<<std::setprecision(17); char type='n';
        switch(entry.second.index()) {
        case 0: out<<std::get<double>(entry.second); break;
        case 1: type='b'; out<<(std::get<bool>(entry.second)?'1':'0'); break;
        case 2: type='s'; out<<std::get<std::string>(entry.second); break;
        case 3: { type='v'; const auto v=std::get<glm::vec3>(entry.second); out<<v.x<<' '<<v.y<<' '<<v.z; break; }
        case 4: { type='c'; const auto v=std::get<glm::vec4>(entry.second); out<<v.x<<' '<<v.y<<' '<<v.z<<' '<<v.w; break; }
        case 5: type='i'; out<<std::get<std::int64_t>(entry.second); break;
        }
        result+=Hex(entry.first); result+=','; result+=type; result+=','; result+=Hex(out.str()); result+=';'; if(result.size()>LuaPropertyMaxBytes) throw std::runtime_error("script properties too large");
    }
    return result;
}
FLuaProperties DecodeLuaProperties(const std::string& text) {
    FLuaProperties result; if(text.empty()) return result;
    if(text.size()>LuaPropertyMaxBytes || text.compare(0,3,"v1;")!=0) throw std::runtime_error("invalid script properties");
    size_t pos=3;
    while(pos<text.size()) {
        const auto end=text.find(';',pos); if(end==std::string::npos) { std::fprintf(stderr,"[Lua Properties] ignored malformed trailing record\n"); break; }
        try {
            const auto a=text.find(',',pos); if(a==std::string::npos || a>=end || a+2>=end || text[a+2]!=',') throw std::runtime_error("invalid record");
            auto name=Unhex(text.substr(pos,a-pos)), value=Unhex(text.substr(a+3,end-a-3)); const char type=text[a+1];
            if(name.empty() || name.size()>128 || result.size()>=LuaPropertyMaxEntries || result.count(name)) throw std::runtime_error("invalid name");
            if(type=='s') { if(value.size()>4096) throw std::runtime_error("string too long"); result.emplace(std::move(name),std::move(value)); }
            else if(type=='b') { if(value!="0" && value!="1") throw std::runtime_error("invalid boolean"); result.emplace(std::move(name),value=="1"); }
            else if(type=='i') { size_t used=0; auto n=std::stoll(value,&used); if(used!=value.size()) throw std::runtime_error("invalid integer"); result.emplace(std::move(name),static_cast<std::int64_t>(n)); }
            else if(type=='n') { size_t used=0; const double n=std::stod(value,&used); if(used!=value.size() || !std::isfinite(n)) throw std::runtime_error("invalid number"); result.emplace(std::move(name),n); }
            else if(type=='v' || type=='c') { glm::vec4 v{}; std::istringstream in(value); if(!(in>>v.x>>v.y>>v.z) || (type=='c' && !(in>>v.w))) throw std::runtime_error("invalid vector"); in>>std::ws; if(!in.eof() || !Finite(v)) throw std::runtime_error("invalid vector"); if(type=='v') result.emplace(std::move(name),glm::vec3(v)); else result.emplace(std::move(name),v); }
            else throw std::runtime_error("invalid type");
        } catch(const std::exception& e) { std::fprintf(stderr,"[Lua Properties] ignored malformed record: %s\n",e.what()); }
        pos=end+1;
    }
    return result;
}
