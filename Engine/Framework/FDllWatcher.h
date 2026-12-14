#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
class FDllWatcher {
public:
    static uint64_t Stamp(const std::filesystem::path& path);
    bool Due();
private:
    std::chrono::steady_clock::time_point next_{};
};
