#pragma once

#include "FLuaScriptAsset.h"
#include <map>
#include <memory>
#include <limits>

struct lua_State;

// Borrowed VM must outlive the cache. Engine-facing code uses UScriptSubsystem.
class FLuaScriptCache
{
public:
    FLuaScriptCache(lua_State* state, std::filesystem::path projectRoot);
    std::shared_ptr<const FLuaScriptAsset> Load(const std::filesystem::path& projectRelativePath);
    std::shared_ptr<const FLuaScriptAsset> FindCached(const std::filesystem::path& path) const;
    std::uint64_t RefreshCount() const noexcept { return refreshCount_; }
    size_t SetSourceLimit(size_t limit) noexcept { const auto old=sourceLimit_; sourceLimit_=limit; return old; }
    void Clear();
    std::shared_ptr<const FLuaScriptAsset> Refresh(const std::filesystem::path& path);
    bool Probe(const std::filesystem::path& path, FLuaSourceRevision& revision) const noexcept;
    bool LastAttempt(const std::filesystem::path& path, bool& existed, FLuaSourceRevision& revision) const noexcept;

private:
    std::uint64_t refreshCount_ = 0;
    size_t sourceLimit_ = (std::numeric_limits<size_t>::max)();
    lua_State* state_;
    std::filesystem::path projectRoot_;
    std::map<std::filesystem::path, std::shared_ptr<const FLuaScriptAsset>> assets_;
    std::map<std::filesystem::path, FLuaSourceRevision> failed_;
    std::map<std::filesystem::path, std::pair<bool,FLuaSourceRevision>> attempts_;
};
