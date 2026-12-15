#pragma once
#include "../Core/EngineAPI.h"
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utility>

// ---------------------------------------------------------------------------
// FArchive (P2) — bidirectional serialization interface.
//
// One Serialize(FArchive&) method per type handles BOTH save and load: each
// ar.Field(key, value) writes when saving and reads when loading, so the two
// directions can never drift. The text archives below operate on one object's
// flat "key = value" field set; the .world reader/writer (P6) drives the
// section structure and hands each object its own archive.
//
// A future editor archive (P8) adds an Edit(UI) mode by subclassing FArchive
// and rendering ImGui widgets in Field()/Color() — the core stays GL-free.
// ---------------------------------------------------------------------------
class ENGINE_API FArchive
{
public:
    virtual ~FArchive() = default;
    virtual bool IsLoading() const = 0;
    // Loading archives can distinguish an omitted legacy field from an
    // explicitly present field whose value is empty or otherwise invalid.
    virtual bool HasField(const char* key) const { return false; }

    virtual void Field(const char* key, float& v)       = 0;
    virtual void Field(const char* key, int& v)         = 0;
    virtual void Field(const char* key, bool& v)        = 0;
    virtual void Field(const char* key, glm::vec2& v)   = 0;
    virtual void Field(const char* key, glm::vec3& v)   = 0;
    virtual void Field(const char* key, std::string& v) = 0;

    // Semantic hint: a color-valued vec3. Base treats it as a plain field; the
    // editor archive renders a color picker.
    virtual void Color(const char* key, glm::vec3& v) { Field(key, v); }
};

// ----- Save: accumulates "key = value" lines -------------------------------
class ENGINE_API FSaveArchive : public FArchive
{
public:
    bool IsLoading() const override { return false; }
    void Field(const char* key, float& v)       override;
    void Field(const char* key, int& v)         override;
    void Field(const char* key, bool& v)        override;
    void Field(const char* key, glm::vec2& v)   override;
    void Field(const char* key, glm::vec3& v)   override;
    void Field(const char* key, std::string& v) override;

    const std::string& str() const { return out_; }
    bool HasField(const char* key) const override { return keys_.count(key) != 0; }
    void RawField(const std::string& key, const std::string& line);
    std::string Ordered(const std::vector<std::string>& order) const;

private:
    std::string out_;
    std::unordered_set<std::string> keys_;
};

// ----- Load: parses "key = value" lines, reads on demand (robust) ----------
class ENGINE_API FLoadArchive : public FArchive
{
public:
    explicit FLoadArchive(const std::string& block, bool deferLandscapeBuild = false);
    std::vector<std::pair<std::string, std::string>> Unconsumed() const;
    std::vector<std::string> FieldOrder() const;
    bool DeferLandscapeBuild() const { return deferLandscapeBuild_; }
    bool IsLoading() const override { return true; }
    bool HasField(const char* key) const override { return kv_.find(key) != kv_.end(); }
    bool PeekInt(const char* key, int& value) const;
    void Field(const char* key, float& v)       override;
    void Field(const char* key, int& v)         override;
    void Field(const char* key, bool& v)        override;
    void Field(const char* key, glm::vec2& v)   override;
    void Field(const char* key, glm::vec3& v)   override;
    void Field(const char* key, std::string& v) override;

private:
    std::unordered_map<std::string, std::string> kv_;
    std::vector<std::pair<std::string, std::string>> lines_;
    bool deferLandscapeBuild_;
    std::unordered_set<std::string> consumed_;
};

// ---------------------------------------------------------------------------
// TFactory — TypeName string -> instance, for load-time construction.
// Each type self-registers via REGISTER_*; Create returns nullptr on unknown
// name (robust). Meyers-singleton table avoids static-init-order issues.
// ---------------------------------------------------------------------------
struct FFactoryEntryView { std::string typeName; std::string displayName; };
template <class Base>
class TFactory
{
public:
    using Creator = Base* (*)();
    static ENGINE_API void Register(const std::string& name, Creator c, FModuleHandle owner = nullptr);
    static ENGINE_API void UnregisterModule(FModuleHandle owner);
    static ENGINE_API Base* Create(const std::string& name);
    static ENGINE_API bool Has(const std::string& name);
    static ENGINE_API std::vector<FFactoryEntryView> EntriesOwnedBy(FModuleHandle owner);
};

class UActorComponent;
class AActor;
using FComponentFactory = TFactory<UActorComponent>;
using FActorFactory     = TFactory<AActor>;

#ifdef ENGINE_DLL_IMPORT
#define REGISTER_COMPONENT(NAME, CLASS) static_assert(false, "Use FModuleRegistrar in IGameModule::Startup");
#define REGISTER_ACTOR(NAME, CLASS) static_assert(false, "Use FModuleRegistrar in IGameModule::Startup");
#else
#define REGISTER_COMPONENT(NAME, CLASS)                                       \
    namespace {                                                               \
        struct CLASS##_Reg {                                                  \
            CLASS##_Reg() { FComponentFactory::Register(                      \
                NAME, []() -> UActorComponent* { return new CLASS(); }); }    \
        } g_##CLASS##_Reg;                                                    \
    }

#define REGISTER_ACTOR(NAME, CLASS)                                           \
    namespace {                                                               \
        struct CLASS##_AReg {                                                 \
            CLASS##_AReg() { FActorFactory::Register(                         \
                NAME, []() -> AActor* { return new CLASS(); }); }             \
        } g_##CLASS##_AReg;                                                   \
    }

#endif // ENGINE_DLL_IMPORT
