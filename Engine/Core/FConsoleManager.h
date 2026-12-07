#pragma once
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <deque>

class IConsoleVariable {
public:
    virtual ~IConsoleVariable() = default;
    virtual void Set(const char* Value) = 0;
    virtual int GetInt() const = 0;
    virtual float GetFloat() const = 0;
    virtual bool GetBool() const = 0;
    virtual std::string GetString() const = 0;
};
class FConsoleManager {
public:
    static FConsoleManager& Get();
    IConsoleVariable* RegisterConsoleVariable(const char* Name, int Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, float Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, bool Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, const char* Default, const char* Help);
    IConsoleVariable* FindConsoleVariable(const char* Name) const;
    void RegisterConsoleVariableSink(std::function<void()> Sink);
    void CallAllConsoleVariableSinks();
private:
    std::unordered_map<std::string, std::unique_ptr<IConsoleVariable>> variables_;
    std::deque<std::function<void()>> sinks_;
    bool dirty_ = false;
};
