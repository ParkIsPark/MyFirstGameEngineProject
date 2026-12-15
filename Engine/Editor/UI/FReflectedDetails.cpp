#ifndef GAME_BUILD
#include "FReflectedDetails.h"
#include "FEditorWidgets.h"
#include "../../Core/Reflection/FClassInfo.h"
#include "../../World/AActor.h"
#include "../../World/UActorComponent.h"
#include "../../World/UWorldSubsystem.h"
#include "imgui.h"
#include <vector>
#include <cstring>
#include <algorithm>
#include <cctype>
static int ResizeString(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* value=static_cast<std::string*>(data->UserData);
        value->resize(static_cast<size_t>(data->BufTextLen)); data->Buf=value->data();
    }
    return 0;
}
bool DrawReflectedDetails(void* object, const std::string& type, EClassKind kind, const std::function<bool(const char*)>& filter, const std::function<void()>& beginEdit, const std::function<void()>& endEdit) {
    bool anyChanged = false;
    const auto& actual = kind == EClassKind::Actor ? typeid(*static_cast<AActor*>(object)) : kind == EClassKind::Component ? typeid(*static_cast<UActorComponent*>(object)) : typeid(*static_cast<UWorldSubsystem*>(object));
    DiagnoseReflectionType(type,kind,actual);
    for (const auto& resolved : ResolveProps(type,kind)) {
        auto* p=resolved.prop;
        void* self = kind == EClassKind::Actor ? resolved.declaring->fromActor(static_cast<AActor*>(object)) : kind == EClassKind::Component ? resolved.declaring->fromComponent(static_cast<UActorComponent*>(object)) : resolved.declaring->fromWorldSubsystem(static_cast<UWorldSubsystem*>(object));
        if (!(p->flags & PF_Editable) || (p->flags & PF_CustomUI) || !filter(p->name)) continue;
        if (!self) { ReportReflectionCastFailure(*resolved.declaring,actual); continue; }
        void* value=static_cast<char*>(self)+p->offset;
        auto edit=[&](auto v, auto widget) { bool changed=widget(v); if(ImGui::IsItemActivated()) beginEdit(); if(changed) { WriteProp(*p,self,&v); anyChanged=true; } if (endEdit && ImGui::IsItemDeactivatedAfterEdit()) endEdit(); };
        switch(p->type) {
        case EPropType::Float: edit(*static_cast<float*>(value), [&](float& v){return ImGui::DragFloat(p->name,&v,.05f);}); break;
        case EPropType::Int: edit(*static_cast<int*>(value), [&](int& v){return ImGui::DragInt(p->name,&v);}); break;
        case EPropType::Bool: edit(*static_cast<bool*>(value), [&](bool& v){return ImGui::Checkbox(p->name,&v);}); break;
        case EPropType::Vec3: edit(*static_cast<glm::vec3*>(value), [&](glm::vec3& v){return EditorWidgets::DragFloatNLocked(type.c_str(),p->name,&v.x,3,.05f);}); break;
        case EPropType::Color: edit(*static_cast<glm::vec4*>(value), [&](glm::vec4& v){return EditorWidgets::DragFloatNLocked(type.c_str(),p->name,&v.x,4,.01f,0.f,1.f,true);}); break;
        case EPropType::String: {
            std::string next=*static_cast<std::string*>(value);
            bool changed=ImGui::InputText(p->name,next.data(),next.capacity()+1,ImGuiInputTextFlags_CallbackResize,ResizeString,&next);
            if(ImGui::IsItemActivated()) beginEdit();
            if(changed) { next.resize(std::strlen(next.c_str())); WriteProp(*p,self,&next); anyChanged=true; }
            if (endEdit && ImGui::IsItemDeactivatedAfterEdit()) endEdit(); break;
        }}
        if (p->reset) {
            ImGui::SameLine(); ImGui::PushID(p->name);
            if (ImGui::SmallButton("Reset")) { beginEdit(); if (ResetProp(*p,self)) anyChanged=true; if (endEdit) endEdit(); }
            ImGui::PopID();
        }
    }
    return anyChanged;
}
#endif
