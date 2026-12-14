#pragma once
#include "UPanelWidget.h"
#include "EngineAPI.h"
class ENGINE_API UVerticalBox : public UPanelWidget {
public: float padding=0; glm::vec2 DesiredSize() const override;
protected: void ArrangeChildren() override;
};
