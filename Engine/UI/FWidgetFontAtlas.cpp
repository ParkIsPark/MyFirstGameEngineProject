#include "FWidgetFontAtlas.h"
#include "FWidgetTextureCache.h"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>

namespace {
constexpr int Page = 1024;
struct FFont {
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info{};
};
}

struct FWidgetFontAtlas::FImpl {
    std::vector<std::unique_ptr<FFont>> fonts;
    std::map<std::pair<float, unsigned>, FGlyph> glyphs;
    std::shared_ptr<FWidgetTextureData> page;
    bool published = false;
    float px = 18.f;
    int x = 1, y = 1, row = 0;
};

FWidgetFontAtlas::FWidgetFontAtlas() : impl_(std::make_unique<FImpl>()) {}
FWidgetFontAtlas::~FWidgetFontAtlas() = default;

bool FWidgetFontAtlas::AddFont(const std::string& ttfPath) {
    namespace fs = std::filesystem;
    std::ifstream file(fs::path(ttfPath), std::ios::binary | std::ios::ate);
#ifdef ENGINE_ROOT_DIR
    if (!file && !fs::path(ttfPath).is_absolute())
        file.open(fs::path(ENGINE_ROOT_DIR) / ttfPath, std::ios::binary | std::ios::ate);
#endif
    if (!file || file.tellg() < 12 || file.tellg() > 64 * 1024 * 1024) return false;
    auto font = std::make_unique<FFont>();
    font->bytes.resize(static_cast<size_t>(file.tellg()));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(font->bytes.data()), font->bytes.size())) return false;
    const int offset = stbtt_GetFontOffsetForIndex(font->bytes.data(), 0);
    if (offset < 0 || size_t(offset) > font->bytes.size() - 12 ||
        !stbtt_InitFont(&font->info, font->bytes.data(), offset)) return false;
    impl_->fonts.push_back(std::move(font));
    return true;
}

void FWidgetFontAtlas::SetPixelSize(float px) {
    if (std::isfinite(px)) impl_->px = std::clamp(px, 1.f, float(Page));
}

const FGlyph* FWidgetFontAtlas::Find(unsigned codepoint) {
    auto& a = *impl_;
    const auto key = std::make_pair(a.px, codepoint);
    if (auto it = a.glyphs.find(key); it != a.glyphs.end()) return &it->second;
    if (codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) return nullptr;
    for (const auto& font : a.fonts) {
        const auto* info = &font->info;
        const int glyph = stbtt_FindGlyphIndex(info, codepoint);
        if (!glyph) continue;
        const float scale = stbtt_ScaleForPixelHeight(info, a.px);
        int x0, y0, x1, y1, advance;
        stbtt_GetGlyphBitmapBox(info, glyph, scale, scale, &x0, &y0, &x1, &y1);
        stbtt_GetGlyphHMetrics(info, glyph, &advance, nullptr);
        const int w = x1 - x0, h = y1 - y0;
        FGlyph result{{float(w), float(h)}, {float(x0), float(y0)}, advance * scale, glm::vec4(0)};
        if (w && h) {
            if (w + 2 > Page || h + 2 > Page) return nullptr;
            const bool wrap = a.x + w + 1 > Page;
            const int x = wrap ? 1 : a.x, y = wrap ? a.y + a.row + 1 : a.y;
            if (y + h + 1 > Page) return nullptr;
            // Keep old UVs stable for every size. Only copy on the first change
            // since publishing a page to a draw list.
            if (!a.page || a.published) {
                auto page = std::make_shared<FWidgetTextureData>(Page, Page, true, a.page ? a.page->id : 0);
                if (a.page) page->pixels = a.page->pixels;
                else page->pixels.resize(Page * Page);
                a.page = std::move(page);
                a.published = false;
            }
            stbtt_MakeGlyphBitmap(info, a.page->pixels.data() + y * Page + x, w, h, Page, scale, scale, glyph);
            result.uv = glm::vec4(float(x), float(y), float(x+w), float(y+h)) / float(Page);
            a.x = x + w + 1;
            a.y = y;
            a.row = wrap ? h : (std::max)(a.row, h);
        }
        return &a.glyphs.emplace(key, result).first->second;
    }
    return nullptr;
}

uint32_t FWidgetFontAtlas::Bind(FWidgetDrawList& list) const {
    const auto& page = impl_->page;
    if (!page) return 0;
    impl_->published = true;
    list.textures[page->id] = page;
    return page->id;
}
FRHITexture* FWidgetFontAtlas::Texture() const {
    return impl_->page ? impl_->page->uploaded.load() : nullptr;
}
bool FWidgetFontAtlas::Dirty() const { return impl_->page && !Texture(); }
