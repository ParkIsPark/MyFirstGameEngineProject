#include "UEditableText.h"
bool UEditableText::OnKeyDown(const FKeyEvent& e) {
    if(e.key==259) { if(!text.empty()) { auto i=text.size()-1; while(i && (static_cast<unsigned char>(text[i])&0xc0)==0x80) --i; text.erase(i); } return true; }
    if(e.key==257 || e.key==335) { if(OnTextCommitted) OnTextCommitted(text); return true; } return false;
}
bool UEditableText::OnChar(unsigned c) {
    if(c<32 || c>0x10ffff || (c>=0xd800 && c<=0xdfff)) return false;
    if(c<0x80) text.push_back(static_cast<char>(c));
    else if(c<0x800) { text.push_back(static_cast<char>(0xc0|(c>>6))); text.push_back(static_cast<char>(0x80|(c&63))); }
    else if(c<0x10000) { text.push_back(static_cast<char>(0xe0|(c>>12))); text.push_back(static_cast<char>(0x80|((c>>6)&63))); text.push_back(static_cast<char>(0x80|(c&63))); }
    else { text.push_back(static_cast<char>(0xf0|(c>>18))); text.push_back(static_cast<char>(0x80|((c>>12)&63))); text.push_back(static_cast<char>(0x80|((c>>6)&63))); text.push_back(static_cast<char>(0x80|(c&63))); } return true;
}

void UEditableText::Paint(FWidgetDrawList& l) const {
    FWidgetDrawElement bg; bg.pos=geometry_.pos; bg.size=geometry_.size; bg.color={.12f,.12f,.12f,1}; l.elements.push_back(bg);
    display_.text=text; display_.font=font; display_.PaintAt(l,geometry_);
}
