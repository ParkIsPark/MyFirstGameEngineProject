#include "FArchive.h"
#include "../World/AActor.h"
#include "../World/UActorComponent.h"

#include <sstream>
#include <iomanip>
#include <cstdio>
#include <algorithm>
#include <stdexcept>
#ifdef ENGINE_DLL_EXPORT
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
#ifdef ENGINE_DLL_EXPORT
void FactoryModuleAnchor() {}
bool IsEngineCreator(const void* creator) {
    HMODULE engine = nullptr, origin = nullptr;
    constexpr DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    return GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(&FactoryModuleAnchor), &engine) &&
           GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(creator), &origin) && engine == origin;
}
#endif
template<class Base> struct FFactoryEntry { typename TFactory<Base>::Creator creator; FModuleHandle owner; };
template<class Base> auto& FactoryTable() {
    static std::unordered_map<std::string, FFactoryEntry<Base>> table;
    return table;
}
}
template<class Base> void TFactory<Base>::Register(const std::string& name, Creator creator, FModuleHandle owner) {
#ifdef ENGINE_DLL_EXPORT
    if (!owner && !IsEngineCreator(reinterpret_cast<const void*>(creator))) {
        std::fputs("[Factory] Rejecting unowned external creator; use FModuleRegistrar in Startup.\n", stderr);
        return;
    }
#endif
    auto& table = FactoryTable<Base>();
    const auto existing = table.find(name);
    if (existing != table.end() && existing->second.owner != owner)
        throw std::invalid_argument("factory type already registered by another owner: " + name);
    table[name] = {creator, owner};
}
template<class Base> void TFactory<Base>::UnregisterModule(FModuleHandle owner) {
    if (!owner) { std::fputs("[Factory] Cannot unregister engine-owned types.\n", stderr); return; }
    auto& table = FactoryTable<Base>();
    for (auto it = table.begin(); it != table.end(); )
        if (it->second.owner == owner) it = table.erase(it); else ++it;
}
template<class Base> Base* TFactory<Base>::Create(const std::string& name) {
    auto& table = FactoryTable<Base>(); auto it = table.find(name);
    return it == table.end() ? nullptr : it->second.creator();
}
template<class Base> bool TFactory<Base>::Has(const std::string& name) {
    return FactoryTable<Base>().find(name) != FactoryTable<Base>().end();
}
template<class Base> std::vector<FFactoryEntryView> TFactory<Base>::EntriesOwnedBy(FModuleHandle owner) {
    std::vector<FFactoryEntryView> result;
    if (!owner) return result;
    for (const auto& entry : FactoryTable<Base>())
        if (entry.second.owner == owner) result.push_back({entry.first, entry.first});
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.displayName < b.displayName; });
    return result;
}
template class TFactory<AActor>;
template class TFactory<UActorComponent>;

// ---- formatting helpers ---------------------------------------------------
static std::string f2s(float v)
{
    std::ostringstream os;
    os << std::setprecision(9) << v;       // round-trip-safe for float
    return os.str();
}
static std::string v2s(const glm::vec3& v)
{
    return f2s(v.x) + " " + f2s(v.y) + " " + f2s(v.z);
}
static std::string trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// ---- FSaveArchive ---------------------------------------------------------
void FSaveArchive::Field(const char* key, float& v)       { keys_.insert(key); out_ += key; out_ += " = " + f2s(v) + "\n"; }
void FSaveArchive::Field(const char* key, int& v)         { keys_.insert(key); out_ += key; out_ += " = " + std::to_string(v) + "\n"; }
void FSaveArchive::Field(const char* key, bool& v)        { keys_.insert(key); out_ += key; out_ += " = "; out_ += (v ? "1" : "0"); out_ += "\n"; }
void FSaveArchive::Field(const char* key, glm::vec2& v)   { keys_.insert(key); out_ += key; out_ += " = " + f2s(v.x) + " " + f2s(v.y) + "\n"; }
void FSaveArchive::Field(const char* key, glm::vec3& v)   { keys_.insert(key); out_ += key; out_ += " = " + v2s(v) + "\n"; }
void FSaveArchive::Field(const char* key, std::string& v)
{
    keys_.insert(key);
    out_ += key;
    out_ += " =";
    if (!v.empty()) out_ += " " + v;
    out_ += "\n";
}

// ---- FLoadArchive ---------------------------------------------------------
bool FLoadArchive::PeekInt(const char* key, int& value) const {
    auto it=kv_.find(key); if(it==kv_.end()) return false;
    std::istringstream input(it->second); return bool(input>>value);
}
FLoadArchive::FLoadArchive(const std::string& block, bool deferLandscapeBuild) : deferLandscapeBuild_(deferLandscapeBuild)
{
    std::istringstream in(block);
    std::string line;
    while (std::getline(in, line))
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;        // skip non key=value lines
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        if (key.empty() || key[0] == '#') continue;   // skip comments / blanks
        kv_[key] = val;
        lines_.emplace_back(key,line);
    }
}

void FLoadArchive::Field(const char* key, float& v)
{
    consumed_.insert(key);
    auto it = kv_.find(key);
    if (it == kv_.end()) return;
    std::istringstream is(it->second); float t; if (is >> t) v = t;
}
void FLoadArchive::Field(const char* key, int& v)
{
    consumed_.insert(key);
    auto it = kv_.find(key);
    if (it == kv_.end()) return;
    std::istringstream is(it->second); int t; if (is >> t) v = t;
}
void FLoadArchive::Field(const char* key, bool& v)
{
    consumed_.insert(key);
    auto it = kv_.find(key);
    if (it == kv_.end()) return;
    const std::string& s = it->second;
    v = (s == "1" || s == "true" || s == "True");
}
void FLoadArchive::Field(const char* key, glm::vec2& v)
{
    consumed_.insert(key);
    auto it = kv_.find(key);
    if (it == kv_.end()) return;
    std::istringstream is(it->second);
    glm::vec2 t = v;
    is >> t.x >> t.y;
    v = t;
}
void FLoadArchive::Field(const char* key, glm::vec3& v)
{
    consumed_.insert(key);
    auto it = kv_.find(key);
    if (it == kv_.end()) return;
    std::istringstream is(it->second);
    glm::vec3 t = v;
    is >> t.x >> t.y >> t.z;        // partial parse leaves untouched components
    v = t;
}
void FLoadArchive::Field(const char* key, std::string& v)
{
    consumed_.insert(key);
    auto it = kv_.find(key);
    if (it != kv_.end()) v = it->second;
}

std::vector<std::pair<std::string, std::string>> FLoadArchive::Unconsumed() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& entry : lines_) if (!consumed_.count(entry.first)) out.push_back(entry);
    return out;
}
std::vector<std::string> FLoadArchive::FieldOrder() const {
    std::vector<std::string> out; for (const auto& entry : lines_) out.push_back(entry.first); return out;
}
void FSaveArchive::RawField(const std::string& key, const std::string& line) {
    keys_.insert(key); out_ += line; out_ += "\n";
}
std::string FSaveArchive::Ordered(const std::vector<std::string>& order) const {
    if (order.empty()) return out_;
    std::vector<std::pair<std::string,std::string>> lines;
    std::istringstream input(out_); std::string line;
    while (std::getline(input,line)) { auto eq=line.find('='); lines.emplace_back(eq==std::string::npos ? std::string() : trim(line.substr(0,eq)),line+"\n"); }
    std::vector<bool> used(lines.size(),false); std::string result;
    for (const auto& key : order) for(size_t i=0;i<lines.size();++i) if (!used[i] && lines[i].first==key) { result+=lines[i].second; used[i]=true; break; }
    for(size_t i=0;i<lines.size();++i) if (!used[i]) result+=lines[i].second;
    return result;
}
