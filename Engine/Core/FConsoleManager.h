#pragma once
#include "EngineAPI.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <deque>
#include <utility>

using FConsoleSinkHandle = std::uint64_t;
class ENGINE_API IConsoleVariable {
public:
    virtual ~IConsoleVariable() = default;
    virtual void Set(const char* Value) = 0;
    virtual int GetInt() const = 0;
    virtual float GetFloat() const = 0;
    virtual bool GetBool() const = 0;
    virtual std::string GetString() const = 0;
};
class ENGINE_API FConsoleManager {
public:
    FConsoleManager() = default;
    FConsoleManager(const FConsoleManager&) = delete;
    FConsoleManager& operator=(const FConsoleManager&) = delete;
    static FConsoleManager& Get();
    IConsoleVariable* RegisterConsoleVariable(const char* Name, int Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, float Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, bool Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, const char* Default, const char* Help);
    IConsoleVariable* FindConsoleVariable(const char* Name) const;
    FConsoleSinkHandle RegisterConsoleVariableSink(std::function<void()> Sink, FModuleHandle owner);
#ifndef ENGINE_DLL_IMPORT
    FConsoleSinkHandle RegisterConsoleVariableSink(std::function<void()> Sink) { return RegisterSinkInternal(std::move(Sink), nullptr); }
#endif
    void UnregisterSink(FConsoleSinkHandle handle);
    void UnregisterSinksForModule(FModuleHandle owner);
    void CallAllConsoleVariableSinks();
private:
    std::unordered_map<std::string, std::unique_ptr<IConsoleVariable>> variables_;
    FConsoleSinkHandle RegisterSinkInternal(std::function<void()> sink, FModuleHandle owner);
    struct FSink { FConsoleSinkHandle handle; std::shared_ptr<std::function<void()>> callback; FModuleHandle owner; };
    std::deque<FSink> sinks_;
    FConsoleSinkHandle nextSinkHandle_ = 1;
    bool dirty_ = false;
};
