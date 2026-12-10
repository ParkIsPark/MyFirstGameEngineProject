#pragma once
#include "../Developer/FDeveloperSettings.h"
#include "../Render/FGraphicsCapabilities.h"
#include <vector>

struct FDeveloperLegacyChoice
{
    ELegacyRendererOverride overrideKind;
    std::string label;
    const FFeatureDescriptor* feature;
    std::string badge;
    std::string details;
};
struct FDeveloperRHIChoice
{
    ERHIBackend backend;
    std::string label;
    const FFeatureDescriptor* feature;
    std::string badge;
    std::string details;
};
struct FDeveloperSettingsDescription
{
    std::vector<FDeveloperLegacyChoice> legacyChoices;
    std::vector<FDeveloperRHIChoice> rhiChoices;
    std::string activeWarning;
    std::string experimentalWarning;
};
// This view-model is implemented with the GL-free settings module.
FDeveloperSettingsDescription DescribeDeveloperSettings(
    const FDeveloperSettings& settings, const FRenderFeatures& features,
    ERayBackendKind activeBackend);
bool DrawDeveloperSettingsPanel(bool& open, FDeveloperSettings& settings,
                               const FDeveloperSettingsDescription& description);
void DrawDeveloperLifecycleBadges(const FDeveloperSettingsDescription& description);
