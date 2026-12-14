#include "UEditableText.h"
#include <algorithm>
bool UEditableText::OnKeyDown(const FKeyEvent& e) {
    caret_=(std::min)(caret_,text.size());
    auto prev=[&](size_t p) { if(p) { --p; while(p && (static_cast<unsigned char>(text[p])&0xc0)==0x80) --p; } return p; };
    auto next=[&](size_t p) { if(p<text.size()) { ++p; while(p<text.size() && (static_cast<unsigned char>(text[p])&0xc0)==0x80) ++p; } return p; };
    if(e.key==263) caret_=prev(caret_);
    else if(e.key==262) caret_=next(caret_);
    else if(e.key==268) caret_=0;
    else if(e.key==269) caret_=text.size();
    else if(e.key==259 && caret_) { auto start=prev(caret_); text.erase(start,caret_-start); caret_=start; }
    else if(e.key==261 && caret_<text.size()) text.erase(caret_,next(caret_)-caret_);
    else if(e.key==257 || e.key==335) { if(OnTextCommitted) OnTextCommitted(text); }
    return e.key!=258;
}
bool UEditableText::OnChar(unsigned c) {
    if(c<32 || c>0x10ffff || (c>=0xd800 && c<=0xdfff)) return true;
    std::string encoded;
    if(c<0x80) encoded.push_back(static_cast<char>(c));
    else if(c<0x800) { encoded.push_back(static_cast<char>(0xc0|(c>>6))); encoded.push_back(static_cast<char>(0x80|(c&63))); }
    else if(c<0x10000) { encoded.push_back(static_cast<char>(0xe0|(c>>12))); encoded.push_back(static_cast<char>(0x80|((c>>6)&63))); encoded.push_back(static_cast<char>(0x80|(c&63))); }
    else { encoded.push_back(static_cast<char>(0xf0|(c>>18))); encoded.push_back(static_cast<char>(0x80|((c>>12)&63))); encoded.push_back(static_cast<char>(0x80|((c>>6)&63))); encoded.push_back(static_cast<char>(0x80|(c&63))); }
    caret_=(std::min)(caret_,text.size()); text.insert(caret_,encoded); caret_+=encoded.size(); return true;
}

void UEditableText::Paint(FWidgetDrawList& l) const {
    FWidgetDrawElement bg; bg.pos=geometry_.pos; bg.size=geometry_.size; bg.color={.12f,.12f,.12f,1}; l.elements.push_back(bg);
    display_.text=text.empty() ? hintText : text; display_.font=font; display_.color=text.empty() ? glm::vec4(.6f,.6f,.6f,1.f) : glm::vec4(1.f); display_.PaintAt(l,geometry_);
    if(focused_) { display_.text=text.substr(0,(std::min)(caret_,text.size())); const float x=display_.DesiredSize().x; FWidgetDrawElement caret; caret.pos=geometry_.pos+glm::vec2(x,2); caret.size={1,(std::max)(0.f,geometry_.size.y-4)}; caret.color={1,1,1,1}; l.elements.push_back(caret); }
}
