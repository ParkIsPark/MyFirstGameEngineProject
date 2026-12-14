#include "FDllWatcher.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
uint64_t FDllWatcher::Stamp(const std::filesystem::path& path) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    return ec ? 0 : static_cast<uint64_t>(time.time_since_epoch().count());
}
uintmax_t FDllWatcher::Size(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return ec ? 0 : size;
}
bool FDllWatcher::Due() {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_) return false;
    next_ = now + std::chrono::seconds(1);
    return true;
}
bool FDllWatcher::Stable(const std::filesystem::path& path) {
    const auto now = std::chrono::steady_clock::now();
    const auto stamp = Stamp(path);
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (!stamp || ec || !size) { candidateStamp_ = 0; candidatePath_.clear(); return false; }
    if (path != candidatePath_ || stamp != candidateStamp_ || size != candidateSize_) {
        candidatePath_ = path; candidateStamp_ = stamp; candidateSize_ = size; changedAt_ = now;
        return false;
    }
    if (now - changedAt_ < std::chrono::milliseconds(500)) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}
