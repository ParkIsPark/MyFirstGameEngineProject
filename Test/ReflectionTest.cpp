#include "../Engine/Core/Reflection/ReflectMacros.h"
#include <cassert>
#include "../Engine/Serialization/FWorldSerializer.h"
#include "../Engine/Core/FModuleRegistrar.h"
#include "../Engine/Mesh/UMeshComponent.h"
#include "../Engine/Serialization/FArchive.h"
#include "../Engine/World/AActor.h"
#include "../Engine/World/UWorld.h"
#include "../Engine/Core/UScene.h"
#include "../Engine/Editor/EditorEngine.h"
#include <memory>
#include <chrono>
#include <filesystem>
#include <stdexcept>
struct Base : AActor { float Speed=1.f; static FClassInfo* StaticClassInfo(); };
struct Derived : Base { int Count=2; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(Base, AActor, "Base") PROP_DEFAULT(Speed, PF_Editable | PF_Saved, 1.f) REFLECT_END()
REFLECT_BEGIN(Derived, Base, "Derived") PROP(Count, PF_Editable | PF_Saved) REFLECT_END()
struct DuplicateSpeed : Base { float Speed=2.f; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(DuplicateSpeed, Base, "DuplicateSpeed") PROP(Speed, PF_Saved) REFLECT_END()
struct IGameInterface { virtual ~IGameInterface()=default; virtual int Marker() const { return 9; } };
struct GameTest : IGameInterface, AActor {
    float Speed=12.f; glm::vec4 Tint{1.f}; int changes=0;
    const char* TypeName() const override { return "GameTest"; }
    static FClassInfo* StaticClassInfo();
};
static void Changed(void* self) { ++static_cast<GameTest*>(self)->changes; }
REFLECT_BEGIN(GameTest, AActor, "GameTest")
 PROP_CB(Speed, PF_Editable | PF_Saved, Changed)
 PROP(Tint, PF_Editable | PF_Saved)
REFLECT_END()
struct DerivedGame : GameTest { int Bonus=42; static FClassInfo* StaticClassInfo(); const char* TypeName() const override { return "DerivedGame"; } };
REFLECT_BEGIN(DerivedGame, GameTest, "DerivedGame") PROP(Bonus, PF_Saved) REFLECT_END()
struct MissingOverride : AActor { float Missing=4; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(MissingOverride, AActor, "MissingOverride") PROP(Missing, PF_Saved) REFLECT_END()
struct Misidentified : AActor { int sentinel=12345; const char* TypeName() const override { return "GameTest"; } };
struct GameRoot : USceneComponent {
    float Speed=7.f; glm::vec4 Tint{1.f,0.f,0.f,1.f};
    std::string_view TypeName() const override { return "GameRoot"; }
    static FClassInfo* StaticClassInfo();
};
REFLECT_BEGIN(GameRoot, USceneComponent, "GameRoot") PROP(Speed, PF_Saved|PF_Editable) PROP(Tint, PF_Saved|PF_Editable) REFLECT_END()
struct LightInfoComponent : USceneComponent { float Brightness=1; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(LightInfoComponent, USceneComponent, "Light") PROP(Brightness, PF_Saved) REFLECT_END()
struct BadNameActor : AActor { int Type=0; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(BadNameActor, AActor, "BadName") PROP(Type, PF_Saved) REFLECT_END()
struct BadIdentityActor : AActor { int Subobject=0; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(BadIdentityActor, AActor, "BadIdentity") PROP(Subobject, PF_Saved) REFLECT_END()
struct MarkerFirst : AActor { int __ReflectedStringV1_4b656570=0; std::string Keep; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(MarkerFirst, AActor, "MarkerFirst") PROP(__ReflectedStringV1_4b656570, PF_Saved) PROP(Keep, PF_Saved) REFLECT_END()
struct MarkerLast : AActor { std::string Keep; int __ReflectedStringV1_4b656570=0; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(MarkerLast, AActor, "MarkerLast") PROP(Keep, PF_Saved) PROP(__ReflectedStringV1_4b656570, PF_Saved) REFLECT_END()
struct LegacyMarker : AActor { int __ReflectedStringEncoding=0; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(LegacyMarker, AActor, "LegacyMarker") PROP(__ReflectedStringEncoding, PF_Saved) REFLECT_END()
struct GameAttachment : UActorComponent { int Strength=7; std::string_view TypeName() const override { return "GameAttachment"; } static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(GameAttachment, UActorComponent, "GameAttachment") PROP(Strength, PF_Editable | PF_Saved) REFLECT_END()
struct StringsFull : AActor { std::string Keep, Removed; const char* TypeName() const override { return "StringsVersion"; } static FClassInfo* StaticClassInfo(); };
struct StringsPartial : AActor { std::string Keep; const char* TypeName() const override { return "StringsVersion"; } static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(StringsFull, AActor, "StringsVersion") PROP(Keep, PF_Saved) PROP(Removed, PF_Saved) REFLECT_END()
REFLECT_BEGIN(StringsPartial, AActor, "StringsVersion") PROP(Keep, PF_Saved) REFLECT_END()
struct FEditorDeletionTestAccess { static bool AddGame(EditorEngine& editor, AActor& actor, const char* type) { editor.editorWorld_=actor.GetWorld(); const bool result=editor.AttachGameComponent(actor, type); editor.editorWorld_=nullptr; return result; } };
int main() {
 { Base object; object.Speed=9.f; const auto& prop=Base::StaticClassInfo()->props[0]; assert(ResetProp(prop,&object) && object.Speed==1.f); assert(!ResetProp(Derived::StaticClassInfo()->props[0],&object)); }
 {
   int owner=0;
   assert(!RegisterClassInfo(MarkerFirst::StaticClassInfo(),&owner));
   assert(!RegisterClassInfo(MarkerLast::StaticClassInfo(),&owner));
   assert(!RegisterClassInfo(LegacyMarker::StaticClassInfo(),&owner));
   assert(RegisterClassInfo(Base::StaticClassInfo(),&owner));
   assert(!RegisterClassInfo(DuplicateSpeed::StaticClassInfo(),&owner));
   UnregisterClassInfoModule(&owner);
   assert(RegisterClassInfo(DuplicateSpeed::StaticClassInfo(),&owner));
   assert(!RegisterClassInfo(Base::StaticClassInfo(),&owner));
   UnregisterClassInfoModule(&owner);
 }
 {
   int versionOwner=0;
   assert(RegisterClassInfo(StringsFull::StaticClassInfo(),&versionOwner));
   FActorFactory::Register("StringsVersion",[]()->AActor* { return new StringsFull; },&versionOwner);
   const std::string legacy="WorldFormat = 3\n[Actor]\nType = StringsVersion\nKeep = plain\nRemoved = legacy text\n";
   std::unique_ptr<UWorld> first(FWorldSerializer::Load(legacy));
   assert(dynamic_cast<StringsFull*>(first->GetScene().Actors[0])->Removed=="legacy text"); first.reset();
   FActorFactory::UnregisterModule(&versionOwner); UnregisterClassInfoModule(&versionOwner);
   assert(RegisterClassInfo(StringsPartial::StaticClassInfo(),&versionOwner));
   FActorFactory::Register("StringsVersion",[]()->AActor* { return new StringsPartial; },&versionOwner);
   std::unique_ptr<UWorld> partial(FWorldSerializer::Load(legacy)); const auto intermediate=FWorldSerializer::Save(*partial); partial.reset();
   FActorFactory::UnregisterModule(&versionOwner); UnregisterClassInfoModule(&versionOwner);
   assert(RegisterClassInfo(StringsFull::StaticClassInfo(),&versionOwner));
   FActorFactory::Register("StringsVersion",[]()->AActor* { return new StringsFull; },&versionOwner);
   std::unique_ptr<UWorld> restored(FWorldSerializer::Load(intermediate)); auto* actor=dynamic_cast<StringsFull*>(restored->GetScene().Actors[0]);
   assert(actor && actor->Keep=="plain" && actor->Removed=="legacy text");
   actor->Removed="  encoded\n[Actor]\n "; const auto encoded=FWorldSerializer::Save(*restored); restored.reset();
   FActorFactory::UnregisterModule(&versionOwner); UnregisterClassInfoModule(&versionOwner);
   assert(RegisterClassInfo(StringsPartial::StaticClassInfo(),&versionOwner));
   FActorFactory::Register("StringsVersion",[]()->AActor* { return new StringsPartial; },&versionOwner);
   partial.reset(FWorldSerializer::Load(encoded)); const auto preserved=FWorldSerializer::Save(*partial); partial.reset();
   FActorFactory::UnregisterModule(&versionOwner); UnregisterClassInfoModule(&versionOwner);
   assert(RegisterClassInfo(StringsFull::StaticClassInfo(),&versionOwner));
   FActorFactory::Register("StringsVersion",[]()->AActor* { return new StringsFull; },&versionOwner);
   restored.reset(FWorldSerializer::Load(preserved)); actor=dynamic_cast<StringsFull*>(restored->GetScene().Actors[0]);
   assert(actor && actor->Removed=="  encoded\n[Actor]\n "); restored.reset();
   FActorFactory::UnregisterModule(&versionOwner); UnregisterClassInfoModule(&versionOwner);
 }
 assert(Base::StaticClassInfo()->sourceFile && std::string(Base::StaticClassInfo()->sourceFile).find("ReflectionTest.cpp") != std::string::npos);
 int owner;
 FModuleRegistrar reg(&owner);
 bool actorMismatch=false, componentMismatch=false;
 try { reg.RegisterActor<GameTest>("Typo"); } catch (const std::invalid_argument&) { actorMismatch=true; }
 try { reg.RegisterComponent<GameRoot>("Typo"); } catch (const std::invalid_argument&) { componentMismatch=true; }
 assert(actorMismatch && componentMismatch && !FActorFactory::Has("Typo") && !FComponentFactory::Has("Typo"));
 assert(reg.RegisterClassInfo(LightInfoComponent::StaticClassInfo()));
 assert(!FindClassInfo("Light", EClassKind::Actor));
 assert(FindClassInfo("Light", EClassKind::Component));
 assert(!reg.RegisterClassInfo(LightInfoComponent::StaticClassInfo()));
 assert(!reg.RegisterClassInfo(BadNameActor::StaticClassInfo()));
 assert(!reg.RegisterClassInfo(BadIdentityActor::StaticClassInfo()));
 reg.UnregisterAll(); assert(!FindClassInfo("Light", EClassKind::Component));
 assert(reg.RegisterClassInfo(LightInfoComponent::StaticClassInfo())); reg.UnregisterAll();
 assert(RegisterClassInfo(Base::StaticClassInfo(), &owner));
 assert(RegisterClassInfo(Derived::StaticClassInfo(), &owner));
 auto props=AllProps("Derived", EClassKind::Actor); assert(props.size()==2);
 Derived d; *reinterpret_cast<float*>(reinterpret_cast<char*>(&d)+props[0]->offset)=3.5f;
 assert(d.Speed==3.5f); assert(std::string(props[1]->name)=="Count");
 assert(RegisterClassInfo(GameTest::StaticClassInfo(), &owner));
 assert(reg.RegisterClassInfo(GameAttachment::StaticClassInfo()));
 reg.RegisterComponent<GameAttachment>("GameAttachment");
 { EditorEngine editor; UWorld attachmentWorld; auto* actor = new AActor(); attachmentWorld.Spawn(actor);
   assert(FEditorDeletionTestAccess::AddGame(editor, *actor, "GameAttachment"));
   auto* component = actor->FindComponent<GameAttachment>(); assert(component); component->Strength = 31;
   const auto path = std::filesystem::temp_directory_path() / ("game-attachment-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".world");
   assert(FWorldSerializer::SaveToFile(attachmentWorld, path.string().c_str()));
   std::unique_ptr<UWorld> copy(FWorldSerializer::LoadFromFile(path.string().c_str()));
   assert(copy);
   auto* restored = copy->GetScene().Actors.at(0)->FindComponent<GameAttachment>(); assert(restored && restored->Strength == 31);
   assert(std::filesystem::remove(path)); }
 assert(RegisterClassInfo(MissingOverride::StaticClassInfo(), &owner));
 { UWorld warnings; auto* a=new MissingOverride; auto* b=new Misidentified; warnings.Spawn(a); warnings.Spawn(b);
   auto out=FWorldSerializer::Save(warnings); assert(b->sentinel==12345 && out.find("Missing = ")==std::string::npos); }
 FActorFactory::Register("GameTest", []() -> AActor* { return new GameTest; }, &owner);
 assert(RegisterClassInfo(DerivedGame::StaticClassInfo(), &owner));
 DerivedGame inherited; inherited.Speed=8.f; AActor* inheritedBase=&inherited;
 auto inheritedProps=ResolveProps("DerivedGame", EClassKind::Actor);
 assert(inheritedProps.size()==3 && inheritedProps[0].declaring->fromActor(inheritedBase)==static_cast<GameTest*>(&inherited));
 FActorFactory::Register("DerivedGame", []() -> AActor* { return new DerivedGame; }, &owner);
 { UWorld inheritedWorld; auto* item=new DerivedGame; item->Speed=11.5f; item->Bonus=17; inheritedWorld.Spawn(item);
   std::unique_ptr<UWorld> inheritedCopy(FWorldSerializer::Load(FWorldSerializer::Save(inheritedWorld)));
   auto* result=dynamic_cast<DerivedGame*>(inheritedCopy->GetScene().Actors[0]); assert(result && result->Speed==11.5f && result->Bonus==17); }
 GameTest temp; assert(static_cast<void*>(static_cast<AActor*>(&temp)) != static_cast<void*>(&temp)); auto gameProps=AllProps("GameTest", EClassKind::Actor); float speed=3.5f; WriteProp(*gameProps[0], &temp, &speed); assert(temp.Speed==3.5f && temp.changes==1);
 UWorld world; auto* actor=new GameTest; actor->Speed=3.5f; actor->Tint=glm::vec4(1,0,0,1); world.Spawn(actor);
 const auto text=FWorldSerializer::Save(world);
 std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(text));
 auto* copy=dynamic_cast<GameTest*>(loaded->GetScene().Actors.at(0)); assert(copy && copy->Speed==3.5f && copy->Tint==glm::vec4(1,0,0,1) && copy->changes==0);
 std::string withUnknown=text; auto at=withUnknown.find("[Actor]\n"); assert(at!=std::string::npos); withUnknown.insert(at+8,"Ghost = 7\n");
 std::unique_ptr<UWorld> unknown(FWorldSerializer::Load(withUnknown)); assert(FWorldSerializer::Save(*unknown).find("Ghost = 7")!=std::string::npos);
 std::string missing=text; auto start=missing.find("Speed = "); auto end=missing.find('\n',start); assert(start!=std::string::npos); missing.erase(start,end-start+1);
 std::unique_ptr<UWorld> defaults(FWorldSerializer::Load(missing)); assert(dynamic_cast<GameTest*>(defaults->GetScene().Actors.at(0))->Speed==12.f);
 FActorFactory::UnregisterModule(&owner);
 auto unknownComponent = withUnknown; auto componentPos = unknownComponent.find("  [Component]\n"); assert(componentPos != std::string::npos);
 unknownComponent.insert(componentPos, "  [Component]\nType = GhostComponent\nGhostValue = 9\n");
 std::unique_ptr<UWorld> fallback(FWorldSerializer::Load(unknownComponent));
 auto restored=FWorldSerializer::Save(*fallback); assert(restored.find("Type = GameTest")!=std::string::npos && restored.find("Ghost = 7")!=std::string::npos && restored.find("GhostValue = 9")!=std::string::npos);
 assert(restored.find("GhostValue = 9") < restored.find("Type = Scene"));
 FActorFactory::Register("GameTest", []() -> AActor* { return new GameTest; }, &owner);
 std::unique_ptr<UWorld> back(FWorldSerializer::Load(restored));
 auto* recovered=dynamic_cast<GameTest*>(back->GetScene().Actors[0]);
 assert(recovered && recovered->Speed==3.5f && recovered->Tint==glm::vec4(1,0,0,1));
 FActorFactory::UnregisterModule(&owner);

 // A missing spatial root remains the root and preserves both attachment levels.
 assert(reg.RegisterClassInfo(GameRoot::StaticClassInfo()));
 FComponentFactory::Register("GameRoot", []() -> UActorComponent* { return new GameRoot; }, &owner);
 UWorld original; auto* parent=new AActor(); parent->name="Parent";
 auto* root=new GameRoot(); root->name="Mover"; parent->SetRootComponent(root);
 root->SetRelativeTransform({3,4,5},{0,20,0},{2,2,2}); root->Speed=3.5f; root->Tint={1,0,0,1};
 auto* mesh=new UMeshComponent(); parent->SetMesh(mesh); mesh->SetRelativeLocation({1,2,3}); original.Spawn(parent);
 auto* child=new AActor(); child->name="Child"; original.Spawn(child); child->RootComponent->AttachTo(root); child->RootComponent->SetRelativeLocation({4,5,6});
 auto originalText=FWorldSerializer::Save(original);
 FComponentFactory::UnregisterModule(&owner); UnregisterClassInfoModule(&owner);
 std::unique_ptr<UWorld> noDll(FWorldSerializer::Load(originalText));
 auto* fallbackParent=noDll->GetScene().Actors[0]; assert(fallbackParent->RootComponent->TypeName()=="GameRoot");
 assert(fallbackParent->mesh->attachParent==fallbackParent->RootComponent);
 assert(noDll->GetScene().Actors[1]->RootComponent->attachParent==fallbackParent->RootComponent);
 auto fallbackText=FWorldSerializer::Save(*noDll);
 auto firstActor=fallbackText.find("[Actor]\n"); auto nextActor=fallbackText.find("[Actor]\n",firstActor+8);
 auto firstRoot=fallbackText.find("Root = 1\n",firstActor); assert(firstRoot<nextActor && fallbackText.find("Root = 1\n",firstRoot+1)>=nextActor);
 assert(reg.RegisterClassInfo(GameRoot::StaticClassInfo()));
 FComponentFactory::Register("GameRoot", []() -> UActorComponent* { return new GameRoot; }, &owner);
 std::unique_ptr<UWorld> restoredWorld(FWorldSerializer::Load(fallbackText));
 auto* restoredParent=restoredWorld->GetScene().Actors[0]; auto* restoredRoot=dynamic_cast<GameRoot*>(restoredParent->RootComponent);
 assert(restoredRoot && restoredRoot->Speed==3.5f && restoredRoot->Tint==glm::vec4(1,0,0,1));
 assert(restoredRoot->relLocation==glm::vec3(3,4,5) && restoredRoot->relScale==glm::vec3(2));
 assert(restoredParent->mesh->attachParent==restoredRoot && restoredParent->mesh->relLocation==glm::vec3(1,2,3));
 assert(restoredWorld->GetScene().Actors[1]->RootComponent->attachParent==restoredRoot && restoredWorld->GetScene().Actors[1]->RootComponent->relLocation==glm::vec3(4,5,6));
 reg.UnregisterAll();
 // Exact round-trip of unknown scene and non-scene components with unsorted keys.
 { UWorld known; auto* a=new AActor(); a->name="Exact"; known.Spawn(a);
   auto exact=FWorldSerializer::Save(known);
   const auto actorAt=exact.find("[Actor]\n")+8; exact.insert(actorAt, "Zulu = 3\nAlpha = 4\nZulu = 5\n");
   exact += "  [Component]\nType = MissingScene\nRoot = 0\nMeshSlot = 0\nPhysicsSlot = 0\nLightSlot = 0\nParentComponent = 0\nEnabled = 1\nName = UnknownScene\nLoc = 1 2 3\nRot = 0 0 0\nScale = 1 1 1\nZebra = 9\nApple = 2\n";
   exact += "  [Component]\nType = MissingNonScene\nRoot = 0\nMeshSlot = 0\nPhysicsSlot = 0\nLightSlot = 0\nParentComponent = -1\nEnabled = 1\nZulu = 8\nAlpha = 1\n";
   std::unique_ptr<UWorld> round(FWorldSerializer::Load(exact)); assert(FWorldSerializer::Save(*round)==exact); }
 UnregisterClassInfoModule(&owner); assert(!FindClassInfo("Derived", EClassKind::Actor));
}
