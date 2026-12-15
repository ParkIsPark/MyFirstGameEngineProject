#include "UWidget.h"
#include <atomic>
namespace { std::atomic<std::uint64_t> treeVersion{1}; }
std::uint64_t WidgetTreeVersion() { return treeVersion.load(std::memory_order_relaxed); }
void InvalidateWidgetTree() { treeVersion.fetch_add(1, std::memory_order_relaxed); }
