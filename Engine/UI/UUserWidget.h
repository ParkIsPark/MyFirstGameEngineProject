#pragma once
#include "UWidget.h"
#include "EngineAPI.h"
class ENGINE_API UUserWidget : public UWidget {
public:
    ~UUserWidget() override;
    virtual void Construct() {}
    bool SetRoot(std::shared_ptr<UWidget> root);
    const std::shared_ptr<UWidget>& Root() const { return root_; }
    bool IsHitTestable() const override { return false; }
protected: void ArrangeChildren() override;
private: std::shared_ptr<UWidget> root_;
};
