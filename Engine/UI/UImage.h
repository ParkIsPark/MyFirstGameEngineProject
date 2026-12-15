#pragma once
#include "UWidget.h"
#include "FWidgetTextureCache.h"
#include "EngineAPI.h"
class ENGINE_API UImage : public UWidget {
public: glm::vec4 color{1}; std::string path; void Paint(FWidgetDrawList&) const override;
    void SetContainedSource(const std::filesystem::path& root, const std::string& relative);
private: mutable FWidgetTextureCache cache_; std::vector<uint8_t> containedBytes_; mutable uint32_t containedId_=0; mutable bool containedAttempted_=false; bool contained_=false;
};
