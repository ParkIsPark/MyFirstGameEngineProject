#pragma once
#include "UWidget.h"
#include "EngineAPI.h"
class ENGINE_API UProgressBar : public UWidget {
public:
    float percent=1.f; bool radial=false;
    glm::vec4 color{0.2f,0.8f,0.5f,1.f}, background{0.1f,0.1f,0.1f,1.f};
    void Paint(FWidgetDrawList&) const override;
};
