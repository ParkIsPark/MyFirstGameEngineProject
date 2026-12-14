#include "FWidgetFontAtlas.h"
#include "FWidgetTextureCache.h"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#include <algorithm>
#include <cmath>
#include <iostream>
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
    bool published = false, warnedFull = false;
    // Reserve a box before packing any glyphs so exhaustion needs no new texels.
    static constexpr int BoxW = 10, BoxH = 14;
    void BeginPage() {
        page = std::make_shared<FWidgetTextureData>(Page, Page, true);
        auto box = std::make_shared<FWidgetGlyphBitmap>();
        box->x = box->y = 1;
        box->width = BoxW;
        box->height = BoxH;
        box->pixels.resize(BoxW * BoxH);
        for (int j = 0; j < BoxH; ++j)
            for (int i = 0; i < BoxW; ++i)
                if (!i || !j || i == BoxW-1 || j == BoxH-1) box->pixels[j*BoxW+i] = 255;
        page->glyphs.push_back(box);
        x = BoxW + 2;
        row = BoxH;
    }
    float px = 18.f;
    int x = 1, y = 1, row = 0;
};

FWidgetFontAtlas::FWidgetFontAtlas() : impl_(std::make_unique<FImpl>()) {}
FWidgetFontAtlas::~FWidgetFontAtlas() = default;

bool FWidgetFontAtlas::AddFont(const std::string& ttfPath) {
    std::ifstream file(ResolveWidgetContent(ttfPath), std::ios::binary | std::ios::ate);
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

bool FWidgetFontAtlas::HasFonts() const { return !impl_->fonts.empty(); }

void FWidgetFontAtlas::SetPixelSize(float px) {
    if (std::isfinite(px)) impl_->px = std::clamp(px, 1.f, float(Page));
}

glm::vec2 FWidgetFontAtlas::VerticalMetrics() const {
    if (impl_->fonts.empty()) return {impl_->px, 0};
    const auto* info=&impl_->fonts.front()->info; int ascent=0, descent=0;
    stbtt_GetFontVMetrics(info,&ascent,&descent,nullptr);
    const float scale=stbtt_ScaleForPixelHeight(info,impl_->px);
    return {std::ceil(ascent*scale), std::ceil(-descent*scale)};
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
            if (!a.page) a.BeginPage();
            const bool wrap = a.x + w + 1 > Page;
            const int x = wrap ? 1 : a.x, y = wrap ? a.y + a.row + 1 : a.y;
            if (w + 2 > Page || y + h + 1 > Page) {
                if (!a.warnedFull) std::cerr << "[WidgetFontAtlas] Page full, using fallback box\n";
                a.warnedFull = true;
                result.uv = glm::vec4(1, 1, 1 + a.BoxW, 1 + a.BoxH) / float(Page);
                return &a.glyphs.emplace(key, result).first->second;
            }
            // Copy only references after publication. Queued lists keep their original prefix.
            if (a.published) {
                auto page = std::make_shared<FWidgetTextureData>(Page, Page, true, a.page->id);
                page->glyphs = a.page->glyphs;
                a.page = std::move(page);
                a.published = false;
            }
            auto bitmap = std::make_shared<FWidgetGlyphBitmap>();
            bitmap->x = x; bitmap->y = y;
            bitmap->width = w; bitmap->height = h;
            bitmap->pixels.resize(size_t(w) * h);
            stbtt_MakeGlyphBitmap(info, bitmap->pixels.data(), w, h, w, scale, scale, glyph);
            a.page->glyphs.push_back(std::move(bitmap));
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
