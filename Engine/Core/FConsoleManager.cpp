#include "FConsoleManager.h"
#include <cstdlib>
#include <cstdio>
#include <sstream>
#include <iomanip>
#include <limits>
#include <type_traits>
#include <stdexcept>

namespace {
template<class T> class TConsoleVariable final : public IConsoleVariable {
public:
    TConsoleVariable(T value, bool& dirty) : value_(value), dirty_(dirty) {}
    void Set(const char* value) override {
        T parsed = Parse(value);
        if (parsed != value_) { value_ = parsed; dirty_ = true; }
    }
    int GetInt() const override { return static_cast<int>(value_); }
    float GetFloat() const override { return static_cast<float>(value_); }
    bool GetBool() const override { return static_cast<bool>(value_); }
    std::string GetString() const override {
        std::ostringstream out; out << std::setprecision(std::numeric_limits<float>::max_digits10) << value_; return out.str();
    }
private:
    static T Parse(const char* value) {
        if constexpr (std::is_same_v<T, bool>) return std::string(value) == "true" || std::strtol(value, nullptr, 10) != 0;
        else if constexpr (std::is_same_v<T, int>) return static_cast<int>(std::strtol(value, nullptr, 10));
        else return std::strtof(value, nullptr);
    }
    T value_; bool& dirty_;
};
}
FConsoleManager& FConsoleManager::Get() { static FConsoleManager instance; return instance; }
#define REGISTER(TYPE) IConsoleVariable* FConsoleManager::RegisterConsoleVariable(const char* Name, TYPE Default, const char* Help) {     (void)Help; auto it = variables_.find(Name); if (it != variables_.end()) return it->second.get();     auto variable = std::make_unique<TConsoleVariable<TYPE>>(Default, dirty_); auto* result = variable.get();     variables_.emplace(Name, std::move(variable)); return result; }
REGISTER(int)
REGISTER(float)
REGISTER(bool)
#undef REGISTER
namespace {
class FStringConsoleVariable final : public IConsoleVariable {
public:
    FStringConsoleVariable(const char* value, bool& dirty) : value_(value), dirty_(dirty) {}
    void Set(const char* value) override { if (value_ != value) { value_ = value; dirty_ = true; } }
    int GetInt() const override { return static_cast<int>(std::strtol(value_.c_str(), nullptr, 10)); }
    float GetFloat() const override { return std::strtof(value_.c_str(), nullptr); }
    bool GetBool() const override { return value_ == "true" || GetInt() != 0; }
    std::string GetString() const override { return value_; }
private:
    std::string value_; bool& dirty_;
};
}
IConsoleVariable* FConsoleManager::RegisterConsoleVariable(const char* name, const char* value, const char* help) {
    (void)help;
    auto found = variables_.find(name);
    if (found != variables_.end()) return found->second.get();
    auto variable = std::make_unique<FStringConsoleVariable>(value, dirty_);
    auto* result = variable.get(); variables_.emplace(name, std::move(variable)); return result;
}
IConsoleVariable* FConsoleManager::FindConsoleVariable(const char* Name) const {
    auto it = variables_.find(Name); return it == variables_.end() ? nullptr : it->second.get();
}
FConsoleSinkHandle FConsoleManager::RegisterConsoleVariableSink(std::function<void()> Sink, FModuleHandle owner) {
    if (!owner) throw std::invalid_argument("module-owned console sink requires an owner");
    return RegisterSinkInternal(std::move(Sink), owner);
}
FConsoleSinkHandle FConsoleManager::RegisterSinkInternal(std::function<void()> Sink, FModuleHandle owner) {
    const auto handle = nextSinkHandle_++;
    sinks_.push_back({handle, std::make_shared<std::function<void()>>(std::move(Sink)), owner});
    return handle;
}
void FConsoleManager::UnregisterSinksForModule(FModuleHandle owner) {
    if (!owner) return;
    for (auto& sink : sinks_) if (sink.owner == owner) sink.callback.reset();
}
void FConsoleManager::UnregisterSink(FConsoleSinkHandle handle) {
    for (auto& sink : sinks_) if (sink.handle == handle) { sink.callback = {}; break; }
}
void FConsoleManager::CallAllConsoleVariableSinks() {
    if (!dirty_) return;
    dirty_ = false;
    const auto count = sinks_.size();
    for (size_t i = 0; i < count; ++i) {
        auto callback = sinks_[i].callback;
        if (!callback) continue;
        try { (*callback)(); }
        catch (const std::exception& error) {
            std::fprintf(stderr,"[Console] Disabling failed sink: %s\n",error.what());
            if (sinks_[i].callback==callback) sinks_[i].callback.reset();
        } catch (...) {
            std::fprintf(stderr,"[Console] Disabling failed sink: unknown exception\n");
            if (sinks_[i].callback==callback) sinks_[i].callback.reset();
        }
    }
}
