#pragma once
#include "../Core/EngineAPI.h"

#include "USubsystem.h"
#include <cstdint>
#include <filesystem>
#include <memory>

class ENGINE_API UAudioSubsystem final : public USubsystem
{
public:
    UAudioSubsystem();
    ~UAudioSubsystem() override;
    UAudioSubsystem(const UAudioSubsystem&) = delete;
    UAudioSubsystem& operator=(const UAudioSubsystem&) = delete;
    void Init() override;
    void Shutdown() override;
    void Tick(float deltaSeconds) override;
    void SetProjectRoot(const std::filesystem::path& root);
    void SetHeadless(bool value);
    std::uint64_t Play(const std::filesystem::path& path, float volume, std::uint64_t world);
    void Stop(std::uint64_t handle) noexcept;
    void SetVolume(std::uint64_t handle, float volume);
    void StopWorld(std::uint64_t world) noexcept;
    bool HasDevice() const noexcept;
    size_t ActiveVoiceCount() const noexcept;
private:
    friend struct FAudioSubsystemTestAccess;
    void HandleVoiceCreationFailure(long result);
    struct FImpl;
    std::unique_ptr<FImpl> impl_;
};
