#pragma once
#include "UWidget.h"
class UPanelWidget : public UWidget {
public:
    virtual bool AddChild(std::shared_ptr<UWidget> child);
    virtual void RemoveChild(UWidget* child);
    const std::vector<std::shared_ptr<UWidget>>& Children() const { return children_; }
    ~UPanelWidget() override;
protected:
    void ArrangeChildren() override;
    std::vector<std::shared_ptr<UWidget>> children_;
};
