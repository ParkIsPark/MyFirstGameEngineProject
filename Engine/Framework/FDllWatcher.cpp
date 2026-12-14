#include "FDllWatcher.h"
uint64_t FDllWatcher::Stamp(const std::filesystem::path& path) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    return ec ? 0 : static_cast<uint64_t>(time.time_since_epoch().count());
}
bool FDllWatcher::Due() {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_) return false;
    next_ = now + std::chrono::seconds(1);
    return true;
}
