#pragma once
#include "UContentWidget.h"
#include "EngineAPI.h"
class ENGINE_API UBorder : public UContentWidget {
public: glm::vec4 color{.2f,.2f,.2f,1.f}; float borderWidth=1.f; void Paint(FWidgetDrawList&) const override;
};
