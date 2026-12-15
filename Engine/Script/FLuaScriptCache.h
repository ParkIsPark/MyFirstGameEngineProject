#pragma once

#include "FLuaScriptAsset.h"
#include <map>
#include <memory>

struct lua_State;

// Borrowed VM must outlive the cache. Engine-facing code uses UScriptSubsystem.
class FLuaScriptCache
{
public:
    FLuaScriptCache(lua_State* state, std::filesystem::path projectRoot);
    std::shared_ptr<const FLuaScriptAsset> Load(const std::filesystem::path& projectRelativePath);
    std::shared_ptr<const FLuaScriptAsset> FindCached(const std::filesystem::path& path) const;
    void Clear();
    std::shared_ptr<const FLuaScriptAsset> Refresh(const std::filesystem::path& path);

private:
    lua_State* state_;
    std::filesystem::path projectRoot_;
    std::map<std::filesystem::path, std::shared_ptr<const FLuaScriptAsset>> assets_;
    struct FFailedRevision { std::filesystem::file_time_type time; std::uintmax_t size; };
    std::map<std::filesystem::path, FFailedRevision> failed_;
};
