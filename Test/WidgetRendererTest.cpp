// powershell -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name WidgetRendererTest
#include "FWidgetRenderer.h"
#include "FWidgetFontAtlas.h"
#include "FWidgetTextureCache.h"
#include <cassert>
#include <iostream>

static void Batch_SameTextureMerges() {
    FWidgetDrawElement rect, glyph;
    glyph.kind = FWidgetDrawElement::Glyph;
    glyph.texture = 1;
    FWidgetDrawList list;
    assert(FWidgetRenderer::BuildBatches(list).empty());
    list.elements.assign(100, rect);
    list.elements.insert(list.elements.end(), 50, glyph);
    const auto batches = FWidgetRenderer::BuildBatches(list);
    assert(batches.size() == 2 && batches[0].count == 100 && batches[1].first == 100 && batches[1].count == 50);
    list.elements = {glyph, rect, glyph};
    assert(FWidgetRenderer::BuildBatches(list).size() == 3);
}

static void FontAtlas_LoadsInter() {
    FWidgetFontAtlas atlas;
    assert(!atlas.Find('A'));
    assert(atlas.AddFont("Content/Engine/Fonts/Inter-Regular.ttf"));
    atlas.SetPixelSize(26);
    const auto* a = atlas.Find('A');
    assert(a && a->advance > 0 && a->size.x > 0 && a->uv.z > a->uv.x);
    assert(atlas.Dirty() && !atlas.Texture());
    assert(!atlas.Find(0x4E00));
    FWidgetDrawList first, next;
    const auto id = atlas.Bind(first);
    assert(id && atlas.Find('A') == a && atlas.Bind(next) == id);
    assert(first.textures.at(id) == next.textures.at(id));
    assert(atlas.Find('B'));
    atlas.Bind(next);
    assert(first.textures.at(id) != next.textures.at(id)); // queued frame stays immutable
    atlas.SetPixelSize(40);
    assert(atlas.Find('A')->advance > a->advance);
}

static void Texture_MissingReturnsZero() {
    FWidgetTextureCache cache;
    assert(!cache.Acquire("Content/Engine/Textures/no-such-image.png"));
}

int main() {
    Batch_SameTextureMerges();
    FontAtlas_LoadsInter();
    Texture_MissingReturnsZero();
    std::cout << "WidgetRendererTest PASS\n";
}
