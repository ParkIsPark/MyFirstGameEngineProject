#include "FDemoHUD.h"
#include "UCanvasPanel.h"
#include "UTextBlock.h"
#include "UButton.h"
#include "USlider.h"
#include "UEditableText.h"
#include "UProgressBar.h"
std::shared_ptr<UCanvasPanel> FDemoHUD::Create() {
    auto root=std::make_shared<UCanvasPanel>();
    auto font=std::make_shared<FWidgetFontAtlas>(); font->AddFont("Content/Engine/Fonts/Inter-Regular.ttf");
    auto label=std::make_shared<UTextBlock>(); label->text="HP 75"; label->font=font;
    FCanvasSlot s; s.anchors.min=s.anchors.max={1,0}; s.offsets={-250,270,220,24}; root->AddChild(label,s);
    auto health=std::make_shared<UProgressBar>(); health->percent=.75f; s.offsets={-250,298,220,20}; root->AddChild(health,s);
    auto button=std::make_shared<UButton>();
    button->OnClicked=[weak=std::weak_ptr<UProgressBar>(health)] { if(auto bar=weak.lock()) bar->percent=bar->percent > .1f ? bar->percent-.1f : 1.f; }; s.anchors.min=s.anchors.max={0,0}; s.offsets={20,45,160,38}; root->AddChild(button,s);
    auto buttonText=std::make_shared<UTextBlock>(); buttonText->text="Click"; buttonText->font=font; buttonText->visibility=EVisibility::HitTestInvisible; button->AddChild(buttonText);
    auto slider=std::make_shared<USlider>(); slider->value=.5f; s.offsets={20,95,160,20}; root->AddChild(slider,s);
    auto gauge=std::make_shared<UProgressBar>(); gauge->radial=true; gauge->percent=.65f; s.offsets={20,130,80,80}; root->AddChild(gauge,s);
    slider->OnValueChanged=[weak=std::weak_ptr<UProgressBar>(gauge)](float value) { if(auto bar=weak.lock()) bar->percent=value; };
    auto edit=std::make_shared<UEditableText>(); edit->font=font; edit->hintText="Type here"; s.offsets={20,220,160,26}; root->AddChild(edit,s);
    return root;
}
