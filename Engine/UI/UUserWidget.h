#pragma once
#include "UWidget.h"
#include "EngineAPI.h"
class ENGINE_API UUserWidget : public UWidget {
public:
    ~UUserWidget() override;
    virtual void Construct() {}
    void EnsureConstructed() { if (!constructed_) { constructed_=true; Construct(); } }
    glm::vec2 DesiredSize() const override { return root_ ? root_->DesiredSize() : glm::vec2(0); }
    bool SetRoot(std::shared_ptr<UWidget> root);
    const std::shared_ptr<UWidget>& Root() const { return root_; }
    bool IsHitTestable() const override { return false; }
protected: void ArrangeChildren() override;
private: bool constructed_=false; std::shared_ptr<UWidget> root_;
};
