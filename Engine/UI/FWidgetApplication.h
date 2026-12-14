#pragma once
#include "UWidget.h"
#include <functional>
class FWidgetApplication {
public:
    void SetViewportRect(glm::vec2 origin, glm::vec2 size);
    void AddToViewport(std::shared_ptr<UWidget> root, int zOrder = 0);
    void RemoveFromViewport(UWidget* root);
    void Tick();
    FInputSnapshot RouteInput(const FInputSnapshot& raw);
    std::shared_ptr<const FWidgetDrawList> TakeDrawList() { return drawList_; }
    bool HasVisibleWidgets() const;
    bool NeedsInputRouting() const;
    UWidget* FocusedWidget() const;
    void SetFocus(UWidget* widget);
    void SetTimeSourceForTest(std::function<double()> source) { clock_ = std::move(source); hasTime_ = false; }
private:
    struct Root { std::shared_ptr<UWidget> widget; int z; };
    std::vector<Root> roots_; glm::vec2 origin_{}, size_{};
    using WidgetPath = std::vector<std::shared_ptr<UWidget>>;
    WidgetPath hover_, captured_[3]; std::weak_ptr<UWidget> focused_; bool consumed_[3]{};
    bool consumedKeys_[349]{}; bool hasConsumedKeys_ = false;
    std::function<double()> clock_; double lastTime_ = 0; bool hasTime_ = false;
    std::shared_ptr<const FWidgetDrawList> drawList_;
    void Layout(); bool Contains(UWidget*) const;
};
