#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

struct FLuaSourceRevision {
    std::uint64_t modified = 0, size = 0, volume = 0, file = 0;
    bool operator==(const FLuaSourceRevision& other) const noexcept {
        return modified == other.modified && size == other.size && volume == other.volume && file == other.file;
    }
    bool operator!=(const FLuaSourceRevision& other) const noexcept { return !(*this == other); }
};

struct FLuaScriptAsset
{
    std::filesystem::path projectRelativePath;
    std::vector<std::byte> compiledChunk;
    // 64-bit FNV-1a over source bytes; an identity indicator, not a security hash.
    std::uint64_t contentHash = 0;
    FLuaSourceRevision revision{};
    std::uintmax_t fileSize = 0;
};
