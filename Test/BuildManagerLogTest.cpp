#include "BuildManager.h"
#include <cassert>
#include <string>
int main() {
    BuildManager manager;
    for (int i=0; i<5000; ++i) manager.Append(std::to_string(i));
    auto log = manager.Snapshot();
    assert(log.size() == 4096 && log.front() == "904" && log.back() == "4999");
    manager.Append(std::string(20000, 'x'));
    log = manager.Snapshot();
    assert(log.size() == 4096 && log.back().size() < 16400 && log.back().find("[truncated]") != std::string::npos);
}
