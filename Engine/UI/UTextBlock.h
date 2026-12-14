#pragma once
#include "UWidget.h"
#include "FWidgetFontAtlas.h"
#include "EngineAPI.h"
#include <string>
class ENGINE_API UTextBlock : public UWidget {
public:
    std::string text; glm::vec4 color{1}; float fontSize=18.f; std::shared_ptr<FWidgetFontAtlas> font;
    void Paint(FWidgetDrawList&) const override;
    void PaintAt(FWidgetDrawList&, const FWidgetGeometry&) const;
    glm::vec2 DesiredSize() const override { return {float(text.size())*fontSize*.5f,fontSize}; }
private: mutable bool warned_=false;
};
