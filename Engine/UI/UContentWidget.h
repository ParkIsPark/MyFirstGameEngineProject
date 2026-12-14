#pragma once
#include "UPanelWidget.h"
class UContentWidget : public UPanelWidget {
public: bool AddChild(std::shared_ptr<UWidget> child) override { return children_.empty() && UPanelWidget::AddChild(std::move(child)); }
};
