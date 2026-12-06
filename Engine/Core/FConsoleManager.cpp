#include "FConsoleManager.h"
#include <cstdlib>
#include <sstream>
#include <iomanip>
#include <limits>
#include <type_traits>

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
IConsoleVariable* FConsoleManager::FindConsoleVariable(const char* Name) const {
    auto it = variables_.find(Name); return it == variables_.end() ? nullptr : it->second.get();
}
void FConsoleManager::RegisterConsoleVariableSink(std::function<void()> Sink) { sinks_.push_back(std::move(Sink)); }
void FConsoleManager::CallAllConsoleVariableSinks() {
    if (!dirty_) return;
    dirty_ = false;
    const auto count = sinks_.size();
    for (size_t i = 0; i < count; ++i) {
        sinks_[i]();
    }
}
