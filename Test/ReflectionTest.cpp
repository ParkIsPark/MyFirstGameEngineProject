#include "../Engine/Core/Reflection/ReflectMacros.h"
#include <cassert>
struct Base { float Speed=1.f; static FClassInfo* StaticClassInfo(); };
struct Derived : Base { int Count=2; static FClassInfo* StaticClassInfo(); };
REFLECT_BEGIN(Base, None) PROP(Speed, PF_Editable | PF_Saved) REFLECT_END()
REFLECT_BEGIN(Derived, Base) PROP(Count, PF_Editable | PF_Saved) REFLECT_END()
int main() {
 int owner;
 assert(RegisterClassInfo(Base::StaticClassInfo(), &owner));
 assert(RegisterClassInfo(Derived::StaticClassInfo(), &owner));
 auto props=AllProps("Derived"); assert(props.size()==2);
 Derived d; *reinterpret_cast<float*>(reinterpret_cast<char*>(&d)+props[0]->offset)=3.5f;
 assert(d.Speed==3.5f); assert(std::string(props[1]->name)=="Count");
 UnregisterClassInfoModule(&owner); assert(!FindClassInfo("Derived"));
}
