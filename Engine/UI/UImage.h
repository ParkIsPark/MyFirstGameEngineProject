#pragma once
#include "UWidget.h"
#include "FWidgetTextureCache.h"
#include "EngineAPI.h"
class ENGINE_API UImage : public UWidget {
public: glm::vec4 color{1}; std::string path; void Paint(FWidgetDrawList&) const override;
private: mutable FWidgetTextureCache cache_;
};
