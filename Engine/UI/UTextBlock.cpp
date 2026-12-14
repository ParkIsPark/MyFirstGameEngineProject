#include "UTextBlock.h"
#include <iostream>
#include <cmath>
#include <vector>
void UTextBlock::Paint(FWidgetDrawList& l) const { PaintAt(l,geometry_); }
void UTextBlock::PaintAt(FWidgetDrawList& l, const FWidgetGeometry& geometry) const {
    if(text.empty()) return;
    if(!font || !font->HasFonts()) { if(!warned_) { std::cerr << "[UTextBlock] Missing font\n"; warned_=true; } return; }
    font->SetPixelSize(fontSize); float x=geometry.pos.x;
    // Shift negative left bearings into the measured layout box.
    float left=0, pen=0; for(size_t i=0;i<text.size();) { unsigned c=static_cast<unsigned char>(text[i++]); unsigned n=0; if((c&0xe0)==0xc0){c&=31;n=1;} else if((c&0xf0)==0xe0){c&=15;n=2;} else if((c&0xf8)==0xf0){c&=7;n=3;} else if(c>=128)c=0xfffd; while(n && i<text.size() && (static_cast<unsigned char>(text[i])&0xc0)==0x80){c=(c<<6)|(static_cast<unsigned char>(text[i++])&63);--n;} if(n)c=0xfffd; const auto* g=font->Find(c); if(g){left=(std::min)(left,pen+g->bearing.x); pen+=g->advance;} else pen+=fontSize*.6f; } x-=left; const float baseline=geometry.pos.y+font->VerticalMetrics().x;
    const auto start=l.elements.size();
    for(size_t i=0;i<text.size();) {
        unsigned c=static_cast<unsigned char>(text[i++]); unsigned remaining=0;
        if((c&0xe0)==0xc0) { c&=31; remaining=1; } else if((c&0xf0)==0xe0) { c&=15; remaining=2; } else if((c&0xf8)==0xf0) { c&=7; remaining=3; } else if(c>=128) c=0xfffd;
        while(remaining && i<text.size() && (static_cast<unsigned char>(text[i])&0xc0)==0x80) { c=(c<<6)|(static_cast<unsigned char>(text[i++])&63); --remaining; } if(remaining) c=0xfffd;
        const auto* glyph=font->Find(c);
        if(!glyph) { FWidgetDrawElement box; box.pos={x,baseline-fontSize*.8f}; box.size={fontSize*.5f,fontSize*.8f}; box.color=color; box.borderWidth=1; l.elements.push_back(box); x+=fontSize*.6f; continue; }
        if(glyph->size.x>0 && glyph->size.y>0) { FWidgetDrawElement e; e.kind=FWidgetDrawElement::Glyph; e.pos={x+glyph->bearing.x,baseline+glyph->bearing.y}; e.size=glyph->size; e.color=color; e.uv=glyph->uv; l.elements.push_back(e); }
        x+=glyph->advance;
    }
    const auto id=font->Bind(l); for(size_t i=start;i<l.elements.size();++i) if(l.elements[i].kind==FWidgetDrawElement::Glyph) l.elements[i].texture=id;
}

glm::vec2 UTextBlock::DesiredSize() const {
    if (!font || !font->HasFonts()) return {float(text.size())*fontSize*.5f,fontSize};
    font->SetPixelSize(fontSize); float width=0, left=0, right=0;
    for (size_t i=0;i<text.size();) {
        unsigned c=static_cast<unsigned char>(text[i++]); unsigned n=0;
        if ((c&0xe0)==0xc0) { c&=31; n=1; } else if ((c&0xf0)==0xe0) { c&=15; n=2; } else if ((c&0xf8)==0xf0) { c&=7; n=3; } else if (c>=128) c=0xfffd;
        while (n && i<text.size() && (static_cast<unsigned char>(text[i])&0xc0)==0x80) { c=(c<<6)|(static_cast<unsigned char>(text[i++])&63); --n; }
        if (n) c=0xfffd;
        const auto* glyph=font->Find(c); if(glyph) { left=(std::min)(left,width+glyph->bearing.x); right=(std::max)(right,width+glyph->bearing.x+glyph->size.x); width+=glyph->advance; } else width+=fontSize*.6f;
    }
    const auto metrics=font->VerticalMetrics(); return {ceilf((std::max)(width,right)-left),metrics.x+metrics.y};
}
