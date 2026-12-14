#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
class FDllWatcher {
public:
    static uint64_t Stamp(const std::filesystem::path& path);
    static uintmax_t Size(const std::filesystem::path& path);
    bool Due();
    bool Stable(const std::filesystem::path& path);
    void Reset() { candidateStamp_ = 0; candidateSize_ = 0; candidatePath_.clear(); }
private:
    std::chrono::steady_clock::time_point next_{}, changedAt_{};
    uint64_t candidateStamp_ = 0;
    uintmax_t candidateSize_ = 0;
    std::filesystem::path candidatePath_;
};
