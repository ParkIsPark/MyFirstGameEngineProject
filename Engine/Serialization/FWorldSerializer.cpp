#include "../Mesh/ULandscapeComponent.h"
#include "FWorldSerializer.h"
#include <cmath>
#include "FArchive.h"
#include "../Core/Reflection/FClassInfo.h"
#include <iomanip>

#include "UWorld.h"
#include "UScene.h"
#include "ACamera.h"
#include "AActor.h"
#include "USceneComponent.h"
#include "UActorComponent.h"
#include "../Script/UScriptComponent.h"
#include "UMeshComponent.h"
#include "ALight.h"
#include "LightComponent.h"
#include "UPhysicsWorld.h"
#include "UPrimitiveComponent.h"
#include "USphereComponent.h"
#include "UBoxComponent.h"
#include "../World/APostProcessVolume.h"

#include <sstream>
#include <fstream>
#include <vector>
#include <unordered_map>
#include <utility>
#include <iostream>
#include <memory>
#include <algorithm>
#include <cctype>
#include <atomic>
#include <filesystem>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace
{
    FWorldSerializer::FWarningSink g_warningSink;
    thread_local bool g_strictReload = false;
    thread_local bool g_strictRuntime = false;
    thread_local std::size_t* g_attachmentVisits = nullptr;
    thread_local std::size_t* g_componentMatchVisits = nullptr;
    thread_local const std::unordered_set<std::string>* g_excludedActors = nullptr;
    thread_local const std::unordered_set<std::string>* g_excludedComponents = nullptr;

    void Warn(const std::string& message)
    {
        if (g_warningSink) g_warningSink(message);
        else std::cerr << "[World] warning: " << message << '\n';
    }

    std::string trim(const std::string& s)
    {
        size_t a = s.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) return "";
        size_t b = s.find_last_not_of(" \t\r\n");
        return s.substr(a, b - a + 1);
    }

    std::string lower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    bool ParseBool(const std::string& text, bool& value)
    {
        const std::string v = lower(trim(text));
        if (v == "1" || v == "true" || v == "yes" || v == "on") { value = true; return true; }
        if (v == "0" || v == "false" || v == "no" || v == "off") { value = false; return true; }
        return false;
    }

    std::string EncodeReflectedString(const std::string& value) {
        static const char digits[]="0123456789abcdef"; std::string result; result.reserve(value.size()*2);
        for (unsigned char c : value) { result+=digits[c>>4]; result+=digits[c&15]; }
        return result;
    }
    bool DecodeReflectedString(const std::string& text, std::string& value) {
        if (text.size()%2) return false;
        auto digit=[](char c) { return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1; };
        std::string decoded; decoded.reserve(text.size()/2);
        for (size_t i=0;i<text.size();i+=2) { int a=digit(text[i]),b=digit(text[i+1]); if(a<0 || b<0) return false; decoded+=char((a<<4)|b); }
        value=std::move(decoded); return true;
    }

    // Loading assigns values without edit callbacks; objects are not attached yet.
    template<class T> void SerializeReflected(FArchive& ar, T* object, const std::string& type)
    {
        constexpr EClassKind kind = std::is_same_v<T,AActor> ? EClassKind::Actor : EClassKind::Component;
        DiagnoseReflectionType(type,kind,typeid(*object));
        for (const FResolvedProp& resolved : ResolveProps(type,kind)) {
            const FPropInfo* p=resolved.prop;
            void* self;
            if constexpr (std::is_same_v<T,AActor>) self=resolved.declaring->fromActor(object);
            else self=resolved.declaring->fromComponent(object);
            if (!self) { ReportReflectionCastFailure(*resolved.declaring,typeid(*object)); continue; }
            if (!(p->flags & PF_Saved) || (p->flags & PF_CustomSerialized)) continue;
            if (!ar.IsLoading() && ar.HasField(p->name)) continue;
            if (ar.IsLoading() && !ar.HasField(p->name)) continue;
            void* address = static_cast<char*>(self) + p->offset;
            switch (p->type) {
            case EPropType::Float: ar.Field(p->name, *static_cast<float*>(address)); break;
            case EPropType::Int: ar.Field(p->name, *static_cast<int*>(address)); break;
            case EPropType::Bool: ar.Field(p->name, *static_cast<bool*>(address)); break;
            case EPropType::Vec3: ar.Field(p->name, *static_cast<glm::vec3*>(address)); break;
            case EPropType::String: {
                auto& target=*static_cast<std::string*>(address);
                int encoding=0;
                const std::string marker="__ReflectedStringV1_"+EncodeReflectedString(p->name);
                if (ar.IsLoading()) {
                    if (ar.HasField(marker.c_str())) ar.Field(marker.c_str(),encoding);
                    else if (auto* load=dynamic_cast<FLoadArchive*>(&ar)) load->PeekInt("__ReflectedStringEncoding",encoding);
                    std::string value; ar.Field(p->name,value);
                    if (encoding==1) { if(!DecodeReflectedString(value,target)) Warn("invalid encoded reflected string"); }
                    else target=std::move(value);
                } else {
                    encoding=1; ar.Field(marker.c_str(),encoding);
                    auto value=EncodeReflectedString(target); ar.Field(p->name,value);
                }
                break;
            }
            case EPropType::Color: {
                auto& color = *static_cast<glm::vec4*>(address);
                std::string value;
                if (!ar.IsLoading()) { std::ostringstream out; out << std::setprecision(9) << color.x << " " << color.y << " " << color.z << " " << color.w; value=out.str(); }
                ar.Field(p->name, value);
                if (ar.IsLoading()) { std::istringstream in(value); glm::vec4 v=color; if (in >> v.x >> v.y >> v.z >> v.w) color=v; }
                break;
            }}
        }
    }
    void SaveUnknown(FSaveArchive& ar, const std::vector<std::pair<std::string,std::string>>& unknown) {
        std::unordered_set<std::string> emitted;
        for (const auto& entry: unknown) if (!ar.HasField(entry.first.c_str()) || emitted.count(entry.first)) {
            ar.RawField(entry.first,entry.second); emitted.insert(entry.first);
        }
    }

    // A spatial proxy preserves unknown types as real attachment targets.
    class FUnknownSceneComponent final : public USceneComponent {
    public:
        explicit FUnknownSceneComponent(std::string type) : type_(std::move(type)) { unknownTypePlaceholder = true; }
        std::string_view TypeName() const override { return type_; }
        void Serialize(FArchive& ar) override {
            if (ar.IsLoading()) {
                for (const char* key : {"Enabled","Name","Loc","Rot","Scale","Root","MeshSlot","PhysicsSlot","LightSlot","ParentComponent"}) if (ar.HasField(key)) present.insert(key);
            }
            if (present.count("Enabled")) UActorComponent::Serialize(ar);
            if (present.count("Name")) ar.Field("Name",name);
            if (present.count("Loc")) ar.Field("Loc",relLocation);
            if (present.count("Rot")) ar.Field("Rot",relRotation);
            if (present.count("Scale")) ar.Field("Scale",relScale);
            if (ar.IsLoading()) UpdateComponentToWorld();
        }
        bool HasOriginal(const char* key) const { return present.count(key)!=0; }
        bool meshSlot = false, physicsSlot = false, lightSlot = false;
        std::unordered_set<std::string> present;
    private:
        std::string type_;
    };

    bool ApplyLegacyMode(int mode, FRenderFeatures& features)
    {
        if (mode < 0 || mode > 2) return false;
        features.hardwareRaster = true;
        features.rayTracing = mode == 1 || mode == 2;
        features.rayTracedShadows = true;
        features.rayTracedGI = true;
        features.rayTracedReflections = true;
        features.rayTracedTranslucency = true;
        return true;
    }

    void SerializePostProcessImpl(FArchive& a, FPostProcessSettings& pp)
    {
        int method = static_cast<int>(pp.ExposureMethod);
        a.Field("ExposureMethod", method);
        if (a.IsLoading()) pp.ExposureMethod = method == 1 ? EExposureMethod::AutoHistogram : EExposureMethod::Manual;
        if (!a.IsLoading() || a.HasField("ExposureBiasEV")) {
            float exposure = pp.GetExposureBiasEV();
            a.Field("ExposureBiasEV", exposure);
            if (a.IsLoading()) pp.SetExposureBiasEV(exposure);
        }
#define PP_FIELD(name) a.Field(#name, pp.name); a.Field("bOverride_" #name, pp.bOverride_##name)
        a.Field("bOverride_ExposureMethod", pp.bOverride_ExposureMethod);
        a.Field("bOverride_ExposureBiasEV", pp.bOverride_ExposureBiasEV);
        PP_FIELD(AutoExposureMinEV); PP_FIELD(AutoExposureMaxEV); PP_FIELD(SpeedUp); PP_FIELD(SpeedDown);
        PP_FIELD(BloomIntensity); PP_FIELD(BloomThreshold); PP_FIELD(BloomSize);
        PP_FIELD(Contrast); PP_FIELD(Saturation); PP_FIELD(VignetteIntensity); PP_FIELD(VignetteRadius);
        PP_FIELD(bFXAA);
#undef PP_FIELD
        a.Field("bOverride_Filters", pp.bOverride_Filters);
        int count = static_cast<int>(pp.Filters.size()); a.Field("FilterCount", count);
        if (a.IsLoading()) pp.Filters.resize(static_cast<size_t>(std::max(0, std::min(count, 1024))));
        for (size_t i = 0; i < pp.Filters.size(); ++i) {
            auto& filter = pp.Filters[i]; const std::string prefix = "Filter" + std::to_string(i) + ".";
            int type = static_cast<int>(filter.Type), location = static_cast<int>(filter.Location);
            a.Field((prefix + "Type").c_str(), type); a.Field((prefix + "Location").c_str(), location);
            a.Field((prefix + "Weight").c_str(), filter.Weight); a.Field((prefix + "Params").c_str(), filter.Params);
            if (a.IsLoading()) {
                filter.Type = static_cast<EPostProcessFilter>(std::max(0, std::min(type, 9)));
                filter.Location = location == 1 ? EPostProcessLocation::AfterTonemap : EPostProcessLocation::BeforeTonemap;
            }
        }
    }

    bool ParseLegacyMode(const std::string& text, int& mode)
    {
        const std::string token = trim(text);
        if (token.empty()) return false;
        try
        {
            size_t consumed = 0;
            const int parsed = std::stoi(token, &consumed);
            if (consumed != token.size() || parsed < 0 || parsed > 2) return false;
            mode = parsed;
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
}

void FWorldSerializer::SerializePostProcess(FArchive& ar, FPostProcessSettings& settings) { SerializePostProcessImpl(ar, settings); }

std::string FWorldSerializer::Save(UWorld& world)
{
    UScene&  sc  = world.GetScene();
    ACamera& cam = world.GetCamera();

    std::string out = "WorldFormat = 3\n\n";

    out += "[World]\n";
    {
        FSaveArchive a;
        if (world.TimeDilation != 1.f) a.Field("TimeDilation", world.TimeDilation);
        if (sc.renderOverrides.shadingModel) { int sm = *sc.renderOverrides.shadingModel; a.Field("ShadingModel", sm); }
        std::string sky = sc.skyHDRI; a.Field("SkyHDRI", sky);
        UPhysicsWorld& phys = world.GetPhysics();
        int gravEnabled = phys.enableFloor ? 1 : 0; a.Field("FloorEnabled", gravEnabled);
        float fy = phys.floorY; a.Field("FloorY", fy);
        glm::vec3 g = phys.gravity; a.Field("Gravity", g);
        out += a.str();
    }
    out += "\n";

    out += "[RenderFeatures]\n";
    {
        FSaveArchive a;
        auto writeBool = [&](const char* key, const std::optional<bool>& value) { if(value) { bool v=*value; a.Field(key,v); } };
        const auto& o=sc.renderOverrides;
        writeBool("Shadows",o.shadows); writeBool("RayTracing",o.rayTracing);
        writeBool("RayTracedShadows",o.rayTracedShadows); writeBool("RayTracedGI",o.rayTracedGI);
        writeBool("RayTracedReflections",o.rayTracedReflections); writeBool("RayTracedTranslucency",o.rayTracedTranslucency);
        out += a.str();
    }
    out += "\n";

    out += "[PostProcess]\n";
    { FSaveArchive a; SerializePostProcess(a, world.PostProcessSettings); out += a.str(); }
    out += "\n";

    out += "[Camera]\n";
    {
        FSaveArchive a;
        glm::vec3 p = cam.eye; a.Field("Position", p);
        float y = cam.yaw, pi = cam.pitch, f = cam.fov;
        a.Field("Yaw", y); a.Field("Pitch", pi); a.Field("Fov", f);
        out += a.str();
    }
    out += "\n";

    std::unordered_map<AActor*,int> actorIndices;
    std::unordered_map<std::string,size_t> actorNameCounts;
    std::unordered_map<const UActorComponent*,int> componentIndices;
    int emittedActorIndex=0;
    for(size_t i=0;i<sc.Actors.size();++i) if(auto* actor=sc.Actors[i]) {
        actorIndices[actor]=emittedActorIndex++; ++actorNameCounts[actor->name];
        const auto& components=actor->Components();
        for(size_t j=0;j<components.size();++j) if(components[j]) componentIndices.emplace(components[j].get(),static_cast<int>(j));
    }
    for (AActor* actor : sc.Actors)
    {
        if (!actor) continue;
        out += "[Actor]\n";
        {
            FSaveArchive a; std::string t = actor->unknownTypeName.empty() ? actor->TypeName() : actor->unknownTypeName;
            a.Field("Type", t); actor->Serialize(a);
            // Parent actor name (scene-graph hierarchy); empty = world root.
            std::string parentName;
            int parentComponent = -1;
            int parentActorIndex = -1;
            if (actor->RootComponent->attachParent && actor->RootComponent->attachParent->GetOwner()) {
                auto* parentActor = actor->RootComponent->attachParent->GetOwner();
                parentName = parentActor->name;
                const auto parentPosition=componentIndices.find(actor->RootComponent->attachParent);
                if(parentPosition!=componentIndices.end() && actor->RootComponent->attachParent!=parentActor->RootComponent) parentComponent=parentPosition->second;
                const auto position=actorIndices.find(parentActor);
                if(position!=actorIndices.end()) parentActorIndex=position->second;
                const auto count=actorNameCounts.find(parentName);
                if (!parentName.empty() && count!=actorNameCounts.end() && count->second==1) parentActorIndex = -1;
            }
            a.Field("Parent", parentName);
            if (parentActorIndex >= 0) a.Field("ParentActorIndex", parentActorIndex);
            if (parentComponent >= 0) a.Field("ParentComponent", parentComponent);
            SerializeReflected(a, actor, actor->TypeName());
            SaveUnknown(a, actor->unknownProps);
            out += a.Ordered(actor->serializedFieldOrder);
        }
        const auto& components = actor->Components();
        for (const auto& owned : components)
        {
            UActorComponent* c = owned.get();
            out += "  [Component]\n";
            FSaveArchive a; std::string t(c->TypeName()); a.Field("Type", t);
            if (!c->defaultSubobjectName.empty()) { std::string name = c->defaultSubobjectName; a.Field("Subobject", name); }
            bool root = c == actor->RootComponent;
            bool meshSlot = c == actor->mesh;
            bool physicsSlot = c == actor->physics;
            bool lightSlot = false;
            if (auto* light = dynamic_cast<ALight*>(actor)) lightSlot = c == light->lightComp;
            if (auto* unknown = dynamic_cast<FUnknownSceneComponent*>(c)) {
                meshSlot = unknown->meshSlot; physicsSlot = unknown->physicsSlot; lightSlot = unknown->lightSlot;
            }
            int parentIndex = -1;
            if (auto* scene = dynamic_cast<USceneComponent*>(c)) {
                const auto found=componentIndices.find(scene->attachParent);
                if(found!=componentIndices.end() && scene->attachParent->GetOwner()==actor) parentIndex=found->second;
            }
            auto* placeholder = dynamic_cast<FUnknownSceneComponent*>(c);
            if (!placeholder || placeholder->HasOriginal("Root") || root) a.Field("Root", root);
            if (!placeholder || placeholder->HasOriginal("MeshSlot") || meshSlot) a.Field("MeshSlot", meshSlot);
            if (!placeholder || placeholder->HasOriginal("PhysicsSlot") || physicsSlot) a.Field("PhysicsSlot", physicsSlot);
            if (!placeholder || placeholder->HasOriginal("LightSlot") || lightSlot) a.Field("LightSlot", lightSlot);
            if (!placeholder || placeholder->HasOriginal("ParentComponent") || parentIndex>=0) a.Field("ParentComponent", parentIndex);
            c->Serialize(a); if (!placeholder) SerializeReflected(a, c, std::string(c->TypeName())); SaveUnknown(a, c->unknownProps); out += a.Ordered(c->serializedFieldOrder);
        }
    }
    return out;
}

bool FWorldSerializer::SaveToFile(UWorld& world, const char* path)
{
    try { return SaveToFile(world, std::filesystem::path(path)); }
    catch (...) { return false; }
}

bool FWorldSerializer::SaveToFile(UWorld& world, const std::filesystem::path& destination)
{
    try {
        const auto text = Save(world);
        static std::atomic<unsigned> sequence{0};
        const auto temp = destination.parent_path() / (destination.filename().wstring() + L".tmp-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++sequence));
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        f.close();
        if (!f || !MoveFileExW(temp.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::error_code ec; std::filesystem::remove(temp, ec);
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[World] Save failed: %s\n", e.what());
        return false;
    } catch (...) {
        std::fputs("[World] Save failed: serialization threw a non-standard exception.\n", stderr);
        return false;
    }
}

UWorld* FWorldSerializer::Load(const std::string& source, const FRenderFeatures& defaults, bool deferLandscapeBuild)
{
    const std::string text = source.compare(0, 3, "\xEF\xBB\xBF", 3)==0 ? source.substr(3) : source;
    // A direct symbol reference forces the concrete script component TU from a
    // static Engine.lib before factory lookup.
    RegisterLandscapeComponentType();
    RegisterScriptComponentType();
    RegisterPostProcessVolumeTypes();
    auto ownedWorld = std::make_unique<UWorld>();
    UWorld* world = ownedWorld.get();
    UScene& sc = world->GetScene();
    (void)defaults; // Profile defaults are resolved at render time, not copied into the world.
    AActor* curActor = nullptr;
    struct ActorParent { AActor* Actor; std::string Name; int ComponentIndex; int ActorIndex; };
    std::vector<ActorParent> pendingParents;
    struct ComponentParent { AActor* Actor; USceneComponent* Component; int Index; bool Present; };
    std::vector<ComponentParent> pendingComponents;
    std::unordered_map<AActor*, std::vector<UActorComponent*>> loadedComponents;
    std::unordered_map<AActor*, std::vector<UActorComponent*>> constructorComponents;
    struct ComponentIndex {
        std::unordered_map<std::string, std::vector<UActorComponent*>> named;
        std::vector<UActorComponent*> unnamed;
        std::unordered_set<UActorComponent*> alive;
    };
    std::unordered_map<AActor*, ComponentIndex> componentIndexes;
    std::unordered_map<AActor*, size_t> unnamedIndices;
    std::unordered_set<UActorComponent*> matchedSubobjects;
    bool actorHasNamedSubobjects = false;

    int worldFormat = 1;
    const size_t firstSection = text.find('[');
    FLoadArchive top(text.substr(0, firstSection));
    top.Field("WorldFormat", worldFormat);
    bool migratedLegacy = false;

    auto flush = [&](const std::string& hdr, const std::string& body)
    {
        if (hdr.empty()) return;                       // top-level (WorldFormat) -> ignore
        FLoadArchive a(body, deferLandscapeBuild);

        if (hdr == "World")
        {
            a.Field("TimeDilation", world->TimeDilation);
            if (a.HasField("ShadingModel")) { int sm=2; a.Field("ShadingModel",sm); sc.renderOverrides.shadingModel=SanitizeShadingModel(sm); }
            if (worldFormat <= 2 && a.HasField("RenderMode"))
            {
                std::string token; a.Field("RenderMode", token);
                int mode = 0;
                if (ParseLegacyMode(token, mode)) {
                    FRenderFeatures f; migratedLegacy = ApplyLegacyMode(mode, f) || migratedLegacy;
                    auto& o=sc.renderOverrides; o.rayTracing=f.rayTracing; o.rayTracedShadows=f.rayTracedShadows;
                    o.rayTracedGI=f.rayTracedGI; o.rayTracedReflections=f.rayTracedReflections;
                    o.rayTracedTranslucency=f.rayTracedTranslucency;
                }
            }
            std::string sky = sc.skyHDRI; a.Field("SkyHDRI", sky); sc.skyHDRI = sky;
            UPhysicsWorld& phys = world->GetPhysics();
            int fe = phys.enableFloor ? 1 : 0; a.Field("FloorEnabled", fe); phys.enableFloor = (fe != 0);
            float fy = phys.floorY; a.Field("FloorY", fy); phys.floorY = fy;
            glm::vec3 g = phys.gravity; a.Field("Gravity", g); phys.gravity = g;
        }
        else if (hdr == "RenderFeatures" && worldFormat >= 3)
        {
            auto readBool = [&](const char* key, std::optional<bool>& destination)
            {
                if (!a.HasField(key)) return;
                std::string value; a.Field(key, value);
                bool parsed = false;
                if (ParseBool(value, parsed)) destination = parsed;
            };
            auto& o=sc.renderOverrides;
            readBool("Shadows", o.shadows); readBool("RayTracing", o.rayTracing);
            readBool("RayTracedShadows", o.rayTracedShadows); readBool("RayTracedGI", o.rayTracedGI);
            readBool("RayTracedReflections", o.rayTracedReflections); readBool("RayTracedTranslucency", o.rayTracedTranslucency);
            if (a.HasField("HardwareRaster")) { std::string value; a.Field("HardwareRaster",value); bool hardware=true;
                if (ParseBool(value,hardware) && !hardware) Warn("HardwareRaster=0 is unsupported; normalized to 1"); }
        }
        else if (hdr == "PostProcess")
        {
            SerializePostProcess(a, world->PostProcessSettings);
        }
        else if (hdr == "Camera")
        {
            ACamera& cam = world->GetCamera();
            glm::vec3 p = cam.eye; a.Field("Position", p); cam.eye = p;
            float y = cam.yaw, pi = cam.pitch, f = cam.fov;
            a.Field("Yaw", y); a.Field("Pitch", pi); a.Field("Fov", f);
            cam.yaw = y; cam.pitch = pi; cam.fov = f;
            cam.SetOrientation(y, pi);                  // rebuild u/v/w (no aspect needed)
        }
        else if (hdr == "Actor")
        {
            std::string type = "Actor"; a.Field("Type", type);
            std::unique_ptr<AActor> ownedActor(g_excludedActors && g_excludedActors->count(type) ? nullptr : FActorFactory::Create(type));
            if (!ownedActor) { Warn("unknown actor type '" + type + "' replaced with Actor"); ownedActor = std::make_unique<AActor>(); ownedActor->unknownTypeName = type; }
            AActor* act = ownedActor.get();
            for (const auto& component : act->Components()) {
                auto* item=component.get(); if(g_componentMatchVisits) ++*g_componentMatchVisits;
                constructorComponents[act].push_back(item);
                auto& lookup=componentIndexes[act]; lookup.alive.insert(item);
                if(item->defaultSubobjectName.empty()) lookup.unnamed.push_back(item);
                else lookup.named[std::string(item->TypeName())+"\n"+item->defaultSubobjectName].push_back(item);
            }
            act->Serialize(a);
            std::string parentName; a.Field("Parent", parentName);
            int parentComponent = -1; a.Field("ParentComponent", parentComponent);
            int parentActorIndex = -1; a.Field("ParentActorIndex", parentActorIndex);
            SerializeReflected(a, act, act->TypeName());
            act->unknownProps = a.Unconsumed();
            act->serializedFieldOrder = a.FieldOrder();
            if (!parentName.empty() || parentActorIndex >= 0) pendingParents.push_back({ act, parentName, parentComponent, parentActorIndex });
            try { world->Spawn(act); }
            catch (...) {
                if (std::find(sc.Actors.begin(), sc.Actors.end(), act) != sc.Actors.end()) ownedActor.release();
                throw;
            }
            ownedActor.release();
            curActor = act;
        }
        else if (hdr == "Component")
        {
            if (!curActor) return;
            std::string type = "Scene"; a.Field("Type", type);
            std::string subobject;
            const bool named = a.HasField("Subobject");
            if (named) a.Field("Subobject", subobject);
            bool root = false, meshSlot = false, physicsSlot = false, lightSlot = false;
            int parentIndex = -1;
            a.Field("Root", root); a.Field("MeshSlot", meshSlot); a.Field("PhysicsSlot", physicsSlot);
            a.Field("LightSlot", lightSlot); a.Field("ParentComponent", parentIndex);
            const size_t index = loadedComponents[curActor].size();
            auto& lookup=componentIndexes[curActor];
            UActorComponent* raw = nullptr;
            bool orphanNative = false;
            const auto usable = [&](UActorComponent* candidate) {
                if(g_componentMatchVisits) ++*g_componentMatchVisits;
                return candidate && lookup.alive.count(candidate) && !matchedSubobjects.count(candidate) &&
                    candidate->TypeName()==type && !candidate->unknownTypePlaceholder;
            };
            if (named) {
                const auto found=lookup.named.find(type+"\n"+subobject);
                if (!subobject.empty() && found!=lookup.named.end())
                    for(auto* candidate:found->second) if(usable(candidate)) { raw=candidate; break; }
                if (!raw) { orphanNative = true; Warn("missing or changed default subobject '" + subobject + "' preserved as placeholder"); }
            } else if (!actorHasNamedSubobjects) {
                const auto& initial=constructorComponents[curActor];
                if(index<initial.size() && usable(initial[index])) raw=initial[index];
            } else {
                const size_t ordinal=unnamedIndices[curActor]++;
                if(ordinal<lookup.unnamed.size() && usable(lookup.unnamed[ordinal])) raw=lookup.unnamed[ordinal];
            }
            std::unique_ptr<UActorComponent> comp;
            if (!raw) {
                if (orphanNative) comp = std::make_unique<FUnknownSceneComponent>(type);
                else if (type == "Box") comp = std::make_unique<UBoxComponent>();
                else if (type == "Sphere") comp = std::make_unique<USphereComponent>();
                else if (!g_excludedComponents || !g_excludedComponents->count(type)) comp.reset(FComponentFactory::Create(type));
                if (!comp) { Warn("unknown component type '" + type + "' preserved as scene component"); comp = std::make_unique<FUnknownSceneComponent>(type); }
                raw = comp.get();
                if (named) raw->defaultSubobjectName = subobject;
            }
            matchedSubobjects.insert(raw);
            try { raw->Serialize(a); }
            catch (const std::exception& error) { if (g_strictReload) throw; Warn("component type '" + type + "' skipped: " + error.what()); loadedComponents[curActor].push_back(nullptr); return; }
            if (auto* unknown = dynamic_cast<FUnknownSceneComponent*>(raw)) { unknown->meshSlot=meshSlot; unknown->physicsSlot=physicsSlot; unknown->lightSlot=lightSlot; }
            if (!dynamic_cast<FUnknownSceneComponent*>(raw)) SerializeReflected(a, raw, std::string(raw->TypeName()));
            raw->unknownProps = a.Unconsumed();
            raw->serializedFieldOrder = a.FieldOrder();
            auto* scene = dynamic_cast<USceneComponent*>(raw);
            glm::vec3 loc, rot, scale;
            if (scene) { loc = scene->relLocation; rot = scene->relRotation; scale = scene->relScale; }
            if (comp) { curActor->AdoptComponent(raw); comp.release(); }
            if (!orphanNative || !curActor->unknownTypeName.empty()) {
                if (root && scene) {
                    auto* oldRoot = curActor->RootComponent;
                    const bool preserve = matchedSubobjects.count(oldRoot) != 0;
                    glm::vec3 oldLoc, oldRot, oldScale;
                    if (preserve) { oldLoc = oldRoot->relLocation; oldRot = oldRoot->relRotation; oldScale = oldRoot->relScale; }
                    curActor->SetRootComponent(scene, preserve);
                    if (preserve && oldRoot != scene) oldRoot->SetRelativeTransform(oldLoc, oldRot, oldScale);
                    if (!preserve && oldRoot != scene) {
                        bool retained = false;
                        for (const auto& component : curActor->Components()) if (component.get() == oldRoot) retained = true;
                        if (!retained) { lookup.alive.erase(oldRoot); for (auto& original : constructorComponents[curActor]) if (original == oldRoot) original = nullptr; }
                    }
                    scene->SetRelativeTransform(loc, rot, scale);
                }
                if (meshSlot) curActor->mesh = dynamic_cast<UMeshComponent*>(raw);
                if (physicsSlot) curActor->physics = dynamic_cast<UShapeComponent*>(raw);
                if (lightSlot) if (auto* light = dynamic_cast<ALight*>(curActor)) light->lightComp = dynamic_cast<LightComponent*>(raw);
            }
            loadedComponents[curActor].push_back(raw);
            if (scene) pendingComponents.push_back({curActor, scene, parentIndex, a.HasField("ParentComponent")});
        }
    };

    std::istringstream in(text);
    std::string line, header, body;
    std::vector<std::pair<std::string, std::string>> sections;
    bool format=false, worldSection=false, actorSection=false, typeRequired=false, hasType=false;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if(g_strictRuntime && !t.empty() && t[0]!='#' && t[0]!=';') {
            if(t.front()=='[') {
                if(t.size()<3 || t.back()!=']' || t.find(']')!=t.size()-1) throw std::runtime_error("malformed level section");
                if(typeRequired && !hasType) throw std::runtime_error("incomplete level record");
                const auto current=trim(t.substr(1,t.size()-2)); if(current.empty()) throw std::runtime_error("empty level section");
                if(current=="World") worldSection=true;
                if(current=="Component" && !actorSection) throw std::runtime_error("component without actor");
                if(current=="Actor") actorSection=true;
                typeRequired=current=="Actor" || current=="Component"; hasType=false;
            } else {
                const auto equals=t.find('='); if(equals==std::string::npos || trim(t.substr(0,equals)).empty()) throw std::runtime_error("malformed level field");
                const auto key=trim(t.substr(0,equals)), value=trim(t.substr(equals+1));
                if(header.empty() && key=="WorldFormat") {
                    if(value!="1" && value!="2" && value!="3") throw std::runtime_error("invalid level format");
                    format=true; worldFormat=value[0]-'0';
                }
                if(typeRequired && key=="Type") { if(value.empty()) throw std::runtime_error("missing level record type"); hasType=true; }
                if(key=="Loc" || key=="Rot" || key=="Scale" || (header=="Camera" && key=="Position")) {
                    std::istringstream values(value); double x,y,z; if(!(values>>x>>y>>z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) throw std::runtime_error("invalid level vector");
                    values>>std::ws; if(!values.eof()) throw std::runtime_error("invalid level vector");
                }
            }
        }
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            if (!header.empty()) sections.emplace_back(header, body);
            header = trim(t.substr(1, t.size() - 2)); body.clear();
        } else body += line + "\n";
    }
    if(g_strictRuntime && (!format || (!worldSection && !actorSection) || (typeRequired && !hasType))) throw std::runtime_error("incomplete level file");
    if (!header.empty()) sections.emplace_back(header, body);
    for (size_t i = 0; i < sections.size(); ++i) {
        if (sections[i].first == "Actor") {
            actorHasNamedSubobjects = false;
            for (size_t j = i + 1; j < sections.size() && sections[j].first != "Actor"; ++j)
                if (sections[j].first == "Component" && FLoadArchive(sections[j].second).HasField("Subobject")) {
                    actorHasNamedSubobjects = true; break;
                }
        }
        flush(sections[i].first, sections[i].second);
    }

    std::unordered_map<USceneComponent*,USceneComponent*> attachments;
    for (const auto& entry : pendingComponents) {
        auto& components = loadedComponents[entry.Actor];
        if (entry.Present && entry.Index == -1) attachments[entry.Component]=nullptr;
        else if (entry.Index >= 0 && static_cast<size_t>(entry.Index) < components.size())
            if (auto* parent = dynamic_cast<USceneComponent*>(components[entry.Index])) attachments[entry.Component]=parent;
    }

    if (migratedLegacy)
        Warn("legacy RenderMode migrated to named render features");
    // Wire scene-graph parents by name (relative transforms were saved as-is, so
    // attaching reproduces the original world transforms).
    std::unordered_map<std::string,AActor*> firstActorByName;
    for(auto* actor:sc.Actors) if(actor) firstActorByName.emplace(actor->name,actor);
    for (auto& pp : pendingParents)
    {
        AActor* parent = nullptr;
        if (pp.ActorIndex >= 0 && static_cast<size_t>(pp.ActorIndex) < sc.Actors.size()) parent = sc.Actors[pp.ActorIndex];
        if (!parent) { const auto found=firstActorByName.find(pp.Name); if(found!=firstActorByName.end()) parent=found->second; }
        if (parent && parent != pp.Actor) {
            USceneComponent* attachment = parent->RootComponent;
            const auto& components = loadedComponents[parent];
            if (pp.ComponentIndex >= 0 && static_cast<size_t>(pp.ComponentIndex) < components.size())
                if (auto* scene = dynamic_cast<USceneComponent*>(components[pp.ComponentIndex])) attachment = scene;
            attachments[pp.Actor->RootComponent]=attachment;
        }
    }

    // Validate the complete proposed graph once, then install links without
    // repeatedly walking and recomputing every ancestor for long chains.
    std::unordered_map<USceneComponent*,int> state;
    std::unordered_map<USceneComponent*,bool> valid;
    for (const auto& pair : attachments) {
        std::vector<USceneComponent*> path; auto* node=pair.first;
        while(node && state[node]==0) {
            state[node]=1; path.push_back(node);
            auto proposed=attachments.find(node); node=proposed==attachments.end()?node->attachParent:proposed->second;
        }
        const bool ok=!node || (state[node]==2 && valid[node]);
        for(auto* item:path) { state[item]=2; valid[item]=ok; }
    }
    std::unordered_map<USceneComponent*,std::unordered_set<USceneComponent*>> detached;
    for(const auto& pair:attachments) if(valid[pair.first] && pair.first->attachParent!=pair.second && pair.first->attachParent)
        detached[pair.first->attachParent].insert(pair.first);
    for(auto& group:detached) {
        auto& siblings=group.first->children;
        siblings.erase(std::remove_if(siblings.begin(),siblings.end(),[&](USceneComponent* child) { if(g_attachmentVisits) ++*g_attachmentVisits; return group.second.count(child)!=0; }),siblings.end());
        for(auto* child:group.second) child->attachParent=nullptr;
    }
    for(const auto& pair:attachments) if(valid[pair.first] && pair.first->attachParent!=pair.second) {
        pair.first->attachParent=pair.second; if(pair.second) pair.second->children.push_back(pair.first);
    }
    for (AActor* a : sc.Actors) if (a) for(const auto& component:a->Components())
        if(auto* scene=dynamic_cast<USceneComponent*>(component.get())) if(!scene->attachParent) scene->UpdateComponentToWorld();
    return ownedWorld.release();
}

UWorld* FWorldSerializer::LoadForReload(const std::string& text, bool deferLandscapeBuild)
{
    struct StrictGuard {
        bool previous = g_strictReload;
        StrictGuard() { g_strictReload = true; }
        ~StrictGuard() { g_strictReload = previous; }
    } guard;
    return Load(text, FRenderFeatures{}, deferLandscapeBuild);
}

UWorld* FWorldSerializer::LoadWithoutModule(const std::string& text, FModuleHandle owner)
{
    std::unordered_set<std::string> actors, components;
    if (owner) {
        for (const auto& entry : FActorFactory::EntriesOwnedBy(owner)) actors.insert(entry.typeName);
        for (const auto& entry : FComponentFactory::EntriesOwnedBy(owner)) components.insert(entry.typeName);
    }
    struct Guard {
        const std::unordered_set<std::string>* actors = g_excludedActors;
        const std::unordered_set<std::string>* components = g_excludedComponents;
        ~Guard() { g_excludedActors = actors; g_excludedComponents = components; }
    } guard;
    g_excludedActors = &actors;
    g_excludedComponents = &components;
    return Load(text);
}

void FWorldSerializer::SetWarningSink(FWarningSink sink)
{
    g_warningSink = std::move(sink);
}
void FWorldSerializer::SetAttachmentVisitCounterForTest(std::size_t* counter) { g_attachmentVisits=counter; }
void FWorldSerializer::SetComponentMatchVisitCounterForTest(std::size_t* counter) { g_componentMatchVisits=counter; }

UWorld* FWorldSerializer::LoadFromFile(const char* path, const FRenderFeatures& defaults)
{
    try { return LoadFromFile(std::filesystem::path(path), defaults); }
    catch (...) { return nullptr; }
}

UWorld* FWorldSerializer::LoadFromFile(const std::filesystem::path& path, const FRenderFeatures& defaults)
{
    std::ifstream f(path);
    if (!f) return nullptr;
    std::stringstream ss; ss << f.rdbuf();
    return Load(ss.str(), defaults);
}

UWorld* FWorldSerializer::LoadEditorFile(const std::filesystem::path& path, const FRenderFeatures& defaults)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open world file");
    std::stringstream stream; stream << f.rdbuf();
    if (f.bad()) throw std::runtime_error("cannot read world file");
    struct Guard {
        bool runtime=g_strictRuntime, reload=g_strictReload;
        Guard() { g_strictRuntime=true; g_strictReload=true; }
        ~Guard() { g_strictRuntime=runtime; g_strictReload=reload; }
    } guard;
    std::string text = stream.str();
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    return Load(text,defaults);
}

UWorld* FWorldSerializer::LoadContainedFile(const std::filesystem::path& path, const std::filesystem::path& root, const FRenderFeatures& defaults)
{
    struct Handle { HANDLE value; ~Handle() { if(value!=INVALID_HANDLE_VALUE) CloseHandle(value); } };
    auto open=[](const std::filesystem::path& file, DWORD access, DWORD flags) {
        return CreateFileW(file.c_str(),access,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,flags,nullptr);
    };
    auto finalPath=[](HANDLE handle) {
        const DWORD n=GetFinalPathNameByHandleW(handle,nullptr,0,FILE_NAME_NORMALIZED);
        if(!n) throw std::runtime_error("cannot resolve level path");
        std::wstring value(n,L'\0'); const DWORD used=GetFinalPathNameByHandleW(handle,value.data(),n,FILE_NAME_NORMALIZED);
        if(!used || used>=n) throw std::runtime_error("cannot resolve level path"); value.resize(used);
        if(value.compare(0,8,L"\\\\?\\UNC\\")==0) value.replace(0,8,L"\\\\");
        else if(value.compare(0,4,L"\\\\?\\")==0) value.erase(0,4);
        return std::filesystem::path(value).lexically_normal();
    };
    auto within=[](const std::filesystem::path& child,const std::filesystem::path& parent) {
        auto it=child.begin(); for(const auto& part:parent) { if(it==child.end() || *it!=part) return false; ++it; } return it!=child.end();
    };
    Handle rootHandle{open(root,FILE_READ_ATTRIBUTES,FILE_FLAG_BACKUP_SEMANTICS)};
    Handle contentHandle{open(root / "Content",FILE_READ_ATTRIBUTES,FILE_FLAG_BACKUP_SEMANTICS)};
    Handle fileHandle{open(path,GENERIC_READ,FILE_FLAG_SEQUENTIAL_SCAN)};
    if(rootHandle.value==INVALID_HANDLE_VALUE || contentHandle.value==INVALID_HANDLE_VALUE || fileHandle.value==INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open level file");
    BY_HANDLE_FILE_INFORMATION info{};
    if(GetFileType(fileHandle.value)!=FILE_TYPE_DISK || !GetFileInformationByHandle(fileHandle.value,&info) || (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) throw std::runtime_error("level is not a regular file");
    const auto resolvedRoot=finalPath(rootHandle.value), resolvedContent=finalPath(contentHandle.value), resolvedFile=finalPath(fileHandle.value);
    if(resolvedRoot!=root.lexically_normal() || !within(resolvedContent,resolvedRoot) || !within(resolvedFile,resolvedContent)) throw std::runtime_error("level path escapes Content");
    std::string text; char buffer[8192]; DWORD count=0;
    while(true) { if(!ReadFile(fileHandle.value,buffer,sizeof(buffer),&count,nullptr)) throw std::runtime_error("cannot read level file"); if(!count) break; text.append(buffer,count); }
    struct StrictGuard { bool runtime=g_strictRuntime, reload=g_strictReload; StrictGuard() { g_strictRuntime=true; g_strictReload=true; } ~StrictGuard() { g_strictRuntime=runtime; g_strictReload=reload; } } guard;
    return Load(text,defaults);
}
