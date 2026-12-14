#pragma once
#include "EngineAPI.h"
#include "EngineAPI.h"
#include "UWidget.h"
class ENGINE_API UPanelWidget : public UWidget {
public:
    bool IsHitTestable() const override { return false; }
    virtual bool AddChild(std::shared_ptr<UWidget> child);
    virtual void RemoveChild(UWidget* child);
    const std::vector<std::shared_ptr<UWidget>>& Children() const { return children_; }
    ~UPanelWidget() override;
protected:
    void ArrangeChildren() override;
    std::vector<std::shared_ptr<UWidget>> children_;
};
