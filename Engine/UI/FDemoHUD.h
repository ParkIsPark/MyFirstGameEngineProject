#pragma once
#include "EngineAPI.h"
#include <memory>
class UCanvasPanel;
class ENGINE_API FDemoHUD {
public: static std::shared_ptr<UCanvasPanel> Create();
};
