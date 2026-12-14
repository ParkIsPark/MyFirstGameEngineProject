#include "FWidgetTextureCache.h"
// Isolate top-first widget decoding from the global flip flag used by HDR skies.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace {
std::atomic<uint32_t> nextTexture{1}; // zero is the untextured shape batch
}

FWidgetTextureData::FWidgetTextureData(int w, int h, bool mask, uint32_t existingId)
    : id(existingId ? existingId : nextTexture.fetch_add(1)), width(w), height(h), alphaOnly(mask) {}

uint32_t FWidgetTextureCache::Acquire(const std::string& path) {
    if (auto it = ids_.find(path); it != ids_.end()) return it->second;
    int w = 0, h = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgba(
        stbi_load(path.c_str(), &w, &h, nullptr, STBI_rgb_alpha), stbi_image_free);
    if (!rgba) return 0;
    auto data = std::make_shared<FWidgetTextureData>(w, h, false);
    data->pixels.assign(rgba.get(), rgba.get() + size_t(w) * h * 4);
    images_.emplace(data->id, data);
    ids_.emplace(path, data->id);
    return data->id;
}

bool FWidgetTextureCache::Bind(FWidgetDrawList& list, uint32_t id) const {
    auto it = images_.find(id);
    if (it == images_.end()) return false;
    list.textures.emplace(id, it->second);
    return true;
}
