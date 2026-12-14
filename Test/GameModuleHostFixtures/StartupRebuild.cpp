#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include <windows.h>
#include <filesystem>
#include <chrono>
#include <stdexcept>
class FStartupRebuildModule : public IGameModule {
public:
    void Startup(FModuleRegistrar&) override {
        wchar_t target[32768] = {}, source[32768] = {};
        if (!GetEnvironmentVariableW(L"M4_TEST_BUILD_TARGET", target, 32768) ||
            !GetEnvironmentVariableW(L"M4_TEST_BUILD_SOURCE", source, 32768))
            throw std::runtime_error("missing rebuild fixture paths");
        std::error_code ec;
        const auto oldTime = std::filesystem::last_write_time(target, ec);
        if (!ec) std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::last_write_time(target, oldTime + std::chrono::seconds(2), ec);
        if (ec) throw std::runtime_error("rebuild fixture copy failed");
    }
};
IMPLEMENT_GAME_MODULE(FStartupRebuildModule)
