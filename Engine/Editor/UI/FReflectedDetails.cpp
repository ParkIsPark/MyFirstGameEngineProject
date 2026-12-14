#ifndef GAME_BUILD
#include "FReflectedDetails.h"
#include "../../Core/Reflection/FClassInfo.h"
#include "imgui.h"
#include <vector>
#include <cstring>
#include <algorithm>
void DrawReflectedDetails(void* object, const std::string& type, EClassKind kind, const std::function<bool(const char*)>& filter, const std::function<void()>& beginEdit) {
    for (const auto& resolved : ResolveProps(type,kind)) {
        auto* p=resolved.prop;
        void* self = kind == EClassKind::Actor ? resolved.declaring->fromActor(static_cast<AActor*>(object)) : resolved.declaring->fromComponent(static_cast<UActorComponent*>(object));
        if (!(p->flags & PF_Editable) || (p->flags & PF_CustomUI) || !filter(p->name)) continue;
        void* value=static_cast<char*>(self)+p->offset;
        auto edit=[&](auto v, auto widget) { bool changed=widget(v); if(ImGui::IsItemActivated()) beginEdit(); if(changed) WriteProp(*p,self,&v); };
        switch(p->type) {
        case EPropType::Float: edit(*static_cast<float*>(value), [&](float& v){return ImGui::DragFloat(p->name,&v,.05f);}); break;
        case EPropType::Int: edit(*static_cast<int*>(value), [&](int& v){return ImGui::DragInt(p->name,&v);}); break;
        case EPropType::Bool: edit(*static_cast<bool*>(value), [&](bool& v){return ImGui::Checkbox(p->name,&v);}); break;
        case EPropType::Vec3: edit(*static_cast<glm::vec3*>(value), [&](glm::vec3& v){return ImGui::DragFloat3(p->name,&v.x,.05f);}); break;
        case EPropType::Color: edit(*static_cast<glm::vec4*>(value), [&](glm::vec4& v){return ImGui::ColorEdit4(p->name,&v.x);}); break;
        case EPropType::String: {
            auto& v=*static_cast<std::string*>(value); std::vector<char> buf(std::max<size_t>(4096,v.size()+1)); std::memcpy(buf.data(),v.c_str(),v.size()+1);
            bool changed=ImGui::InputText(p->name,buf.data(),buf.size()); if(ImGui::IsItemActivated()) beginEdit(); if(changed) { std::string next(buf.data()); WriteProp(*p,self,&next); } break;
        }}
    }
}
#endif
