#include "../Engine/Core/Reflection/ReflectMacros.h"
#include <cassert>
#include "../Engine/Serialization/FWorldSerializer.h"
#include "../Engine/Serialization/FArchive.h"
#include "../Engine/World/AActor.h"
#include "../Engine/World/UWorld.h"
#include "../Engine/Core/UScene.h"
#include <memory>
#include <fstream>
#include <sstream>
struct Base { float Speed=1.f; static FClassInfo* StaticClassInfo(); };
struct Derived : Base { int Count=2; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(Base, None) PROP(Speed, PF_Editable | PF_Saved) REFLECT_END()
REFLECT_BEGIN(Derived, Base) PROP(Count, PF_Editable | PF_Saved) REFLECT_END()
struct GameTest : AActor {
    float Speed=12.f; glm::vec4 Tint{1.f}; int changes=0;
    const char* TypeName() const override { return "GameTest"; }
    static FClassInfo* StaticClassInfo();
};
static void Changed(void* self) { ++static_cast<GameTest*>(self)->changes; }
REFLECT_BEGIN(GameTest, None)
 PROP_CB(Speed, PF_Editable | PF_Saved, Changed)
 PROP(Tint, PF_Editable | PF_Saved)
REFLECT_END()
int main() {
 int owner;
 assert(RegisterClassInfo(Base::StaticClassInfo(), &owner));
 assert(RegisterClassInfo(Derived::StaticClassInfo(), &owner));
 auto props=AllProps("Derived"); assert(props.size()==2);
 Derived d; *reinterpret_cast<float*>(reinterpret_cast<char*>(&d)+props[0]->offset)=3.5f;
 assert(d.Speed==3.5f); assert(std::string(props[1]->name)=="Count");
 assert(RegisterClassInfo(GameTest::StaticClassInfo(), &owner));
 FActorFactory::Register("GameTest", []() -> AActor* { return new GameTest; }, &owner);
 GameTest temp; auto gameProps=AllProps("GameTest"); float speed=3.5f; WriteProp(*gameProps[0], &temp, &speed); assert(temp.Speed==3.5f && temp.changes==1);
 UWorld world; auto* actor=new GameTest; actor->Speed=3.5f; actor->Tint=glm::vec4(1,0,0,1); world.Spawn(actor);
 const auto text=FWorldSerializer::Save(world);
 std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(text));
 auto* copy=dynamic_cast<GameTest*>(loaded->GetScene().Actors.at(0)); assert(copy && copy->Speed==3.5f && copy->Tint==glm::vec4(1,0,0,1));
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
 UnregisterClassInfoModule(&owner); assert(!FindClassInfo("Derived"));
 std::ifstream sample("Content/Samples/Batch2Showcase.world", std::ios::binary);
 if (sample) { std::ostringstream input; input << sample.rdbuf(); std::unique_ptr<UWorld> w(FWorldSerializer::Load(input.str())); std::ofstream out(".superpowers/sdd/plan13-game-module/M3-sample-saved.world", std::ios::binary); out << FWorldSerializer::Save(*w); }

}
