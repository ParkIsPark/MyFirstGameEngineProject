#pragma once
#include "EngineAPI.h"
#include "UPanelWidget.h"
class ENGINE_API UContentWidget : public UPanelWidget {
public: bool AddChild(std::shared_ptr<UWidget> child) override { return children_.empty() && UPanelWidget::AddChild(std::move(child)); }
};
