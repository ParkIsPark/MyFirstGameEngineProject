#pragma once
#include "EngineAPI.h"
#include "FWidgetDrawList.h"
#include <atomic>
#include <filesystem>
#include <string>

class FRHITexture;
std::filesystem::path ResolveWidgetContent(const std::string& path);

struct FWidgetGlyphBitmap {
    int x, y, width, height;
    std::vector<uint8_t> pixels;
};

struct ENGINE_API FWidgetTextureData {
    FWidgetTextureData(int w, int h, bool mask, uint32_t existingId = 0);
    const uint32_t id;
    const int width, height;
    const bool alphaOnly;
    std::vector<uint8_t> pixels;
    // Atlas snapshots share immutable bitmaps, in append order. Images use pixels.
    std::vector<std::shared_ptr<const FWidgetGlyphBitmap>> glyphs;
    // Non-owning. Only the render thread may dereference this handle.
    mutable std::atomic<FRHITexture*> uploaded{nullptr};
};

class ENGINE_API FWidgetTextureCache {
public:
    uint32_t Acquire(const std::string& contentPath);
    uint32_t AcquireBytes(const std::vector<uint8_t>& bytes);
    bool Bind(FWidgetDrawList& list, uint32_t id) const;
private:
    std::unordered_map<std::string, uint32_t> ids_;
    std::unordered_map<uint32_t, std::shared_ptr<const FWidgetTextureData>> images_;
};
