#include "FWidgetTextureCache.h"
#include <cstdio>
#include <iostream>
#include <algorithm>
#include <cwctype>
#include <climits>
// Isolate top-first widget decoding from the global flip flag used by HDR skies.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace {
std::atomic<uint32_t> nextTexture{1}; // zero is the untextured shape batch
}

FWidgetTextureData::FWidgetTextureData(int w, int h, bool mask, uint32_t existingId)
    : id(existingId ? existingId : nextTexture.fetch_add(1)), width(w), height(h), alphaOnly(mask) {}

std::filesystem::path ResolveWidgetContent(const std::string& path) {
    namespace fs = std::filesystem;
    auto relative = fs::u8path(path).lexically_normal();
    if (relative.is_absolute() || relative.empty()) return relative;
    auto first = relative.begin()->wstring();
    std::transform(first.begin(), first.end(), first.begin(), [](wchar_t c) { return std::towlower(c); });
    if (first != L"content") relative = fs::path("Content") / relative;
    std::error_code ec;
    if (fs::is_regular_file(relative, ec)) return relative;
#ifdef ENGINE_ROOT_DIR
    return fs::path(ENGINE_ROOT_DIR) / relative;
#else
    return relative;
#endif
}

uint32_t FWidgetTextureCache::Acquire(const std::string& path) {
    if (auto it = ids_.find(path); it != ids_.end()) return it->second;
    int w = 0, h = 0;
    FILE* input = nullptr;
    _wfopen_s(&input, ResolveWidgetContent(path).c_str(), L"rb");
    std::unique_ptr<FILE, decltype(&std::fclose)> file(input, std::fclose);
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgba(
        file ? stbi_load_from_file(file.get(), &w, &h, nullptr, STBI_rgb_alpha) : nullptr, stbi_image_free);
    if (!rgba) {
        std::cerr << "[WidgetTexture] Cannot load " << path << '\n';
        ids_.emplace(path, 0);
        return 0;
    }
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
uint32_t FWidgetTextureCache::AcquireBytes(const std::vector<uint8_t>& bytes) {
    if(bytes.empty() || bytes.size()>static_cast<size_t>(INT_MAX)) return 0;
    int w=0,h=0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgba(stbi_load_from_memory(bytes.data(),static_cast<int>(bytes.size()),&w,&h,nullptr,STBI_rgb_alpha),stbi_image_free);
    if(!rgba) return 0;
    auto data=std::make_shared<FWidgetTextureData>(w,h,false);
    data->pixels.assign(rgba.get(),rgba.get()+size_t(w)*h*4);
    images_.emplace(data->id,data); return data->id;
}
