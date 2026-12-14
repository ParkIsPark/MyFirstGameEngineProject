#pragma once
#include "EngineAPI.h"
#include "UPanelWidget.h"
struct FAnchors { glm::vec2 min{0}, max{0}; };
struct FCanvasSlot { FAnchors anchors; glm::vec4 offsets{0}; glm::vec2 alignment{0}; int zOrder = 0; };
class ENGINE_API UCanvasPanel : public UPanelWidget {
public:
    bool AddChild(std::shared_ptr<UWidget> child) override;
    bool AddChild(std::shared_ptr<UWidget> child, const FCanvasSlot& slot);
    void RemoveChild(UWidget* child) override;
    FCanvasSlot* Slot(UWidget* child);
    std::vector<UWidget*> OrderedChildren() const;
protected: void ArrangeChildren() override;
private: std::vector<FCanvasSlot> slots_;
};
