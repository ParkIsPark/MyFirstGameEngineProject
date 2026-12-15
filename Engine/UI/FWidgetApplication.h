#pragma once
#include "EngineAPI.h"
#include "UWidget.h"
#include <functional>
#include <unordered_set>
#include <unordered_map>
class ENGINE_API FWidgetApplication {
public:
    void SetViewportRect(glm::vec2 origin, glm::vec2 size);
    void AddToViewport(std::shared_ptr<UWidget> root, int zOrder = 0);
    void RemoveFromViewport(UWidget* root);
    void ClearViewport();
    void Tick();
    FInputSnapshot RouteInput(const FInputSnapshot& raw);
    std::shared_ptr<const FWidgetDrawList> TakeDrawList() { return drawList_; }
    bool HasVisibleWidgets() const;
    bool NeedsInputRouting();
    bool HasRoots() const { return !roots_.empty(); }
    UWidget* FocusedWidget() const;
    void SetFocus(UWidget* widget);
    void SetTimeSourceForTest(std::function<double()> source) { clock_ = std::move(source); hasTime_ = false; }
    void SetContainsVisitCounterForTest(std::size_t* counter) { containsVisits_ = counter; }
    void SetHoverVisitCounterForTest(std::size_t* counter) { hoverVisits_ = counter; }
    void SetRemovalVisitCounterForTest(std::size_t* counter) { removalVisits_ = counter; }
private:
    struct Root { std::shared_ptr<UWidget> widget; int z; std::uint64_t serial; };
    std::vector<Root> roots_; glm::vec2 origin_{}, size_{};
    using WidgetPath = std::vector<std::shared_ptr<UWidget>>;
    std::vector<std::weak_ptr<UWidget>> hover_; std::weak_ptr<UWidget> captured_[3], focused_;
    struct CaptureVisibility { std::weak_ptr<UWidget> widget; std::uint64_t hiddenVersion; };
    std::vector<CaptureVisibility> capturedVisibility_[3];
    std::uint64_t capturedVersion_[3]{}, rootSerial_ = 0, focusVersion_ = 0; bool consumed_[8]{};
    bool consumedKeys_[349]{}; bool hasConsumedKeys_ = false;
    std::function<double()> clock_; double lastTime_ = 0; bool hasTime_ = false;
    std::shared_ptr<const FWidgetDrawList> drawList_;
    std::unordered_set<UWidget*> rootWidgets_;
    struct Membership { std::uint64_t version=0; bool visible=false; };
    mutable std::unordered_map<UWidget*,Membership> membership_;
    std::size_t* containsVisits_ = nullptr;
    std::size_t* hoverVisits_ = nullptr;
    std::size_t* removalVisits_ = nullptr;
    void Layout(); void ClearCapture(int button); void PruneCaptures(); bool Contains(UWidget*) const;
};
