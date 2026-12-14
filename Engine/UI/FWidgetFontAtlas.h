#pragma once
#include "EngineAPI.h"
#include "FWidgetDrawList.h"
#include <string>

class FRHITexture;
struct FGlyph {
    glm::vec2 size, bearing; // top-left relative to the baseline, positive Y down
    float advance;
    glm::vec4 uv; // min.xy, max.xy
};

class ENGINE_API FWidgetFontAtlas {
public:
    FWidgetFontAtlas();
    ~FWidgetFontAtlas();
    bool AddFont(const std::string& ttfPath);
    bool HasFonts() const;
    void SetPixelSize(float px);
    const FGlyph* Find(unsigned codepoint);
    glm::vec2 VerticalMetrics() const; // ascent and descent in pixels
    // Bind after Find. A later glyph cannot change pixels in an earlier draw list.
    uint32_t Bind(FWidgetDrawList& list) const;
    // Borrowed upload status only. Dereference solely on the owning render thread.
    FRHITexture* Texture() const;
    bool Dirty() const;
private:
    struct FImpl;
    std::unique_ptr<FImpl> impl_;
};
