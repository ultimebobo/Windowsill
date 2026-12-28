// Read optional lighting textures from verified engine material layouts.
#pragma once
#include "core/EngineClass.h"
#include <RE/B/BSLightingShaderMaterialEnvmap.h>
#include <RE/B/BSLightingShaderMaterialGlowmap.h>
#include <RE/B/BSLightingShaderMaterialLODLandscape.h>
#include <RE/B/BSLightingShaderMaterialMultiLayerParallax.h>

namespace ws
{
struct LightingMaterialTextures
{
    RE::NiSourceTexture* glow{};
    RE::NiSourceTexture* environmentMask{};
    RE::NiSourceTexture* environment{};
    RE::NiSourceTexture* terrainNoise{};
};

// Use the same optional inputs for rendering and for pane cache fingerprints.
inline LightingMaterialTextures ReadLightingMaterialTextures(const RE::BSLightingShaderMaterialBase& material,
                                                             RE::BSShaderMaterial::Feature feature,
                                                             bool includeEnvironment)
{
    using Feature = RE::BSShaderMaterial::Feature;
    switch (feature)
    {
    case Feature::kGlowMap:
        if (const auto* glow = CheckedEngineCast<RE::BSLightingShaderMaterialGlowmap>(&material))
        {
            return {.glow = glow->glowTexture.get()};
        }
        break;
    case Feature::kEnvironmentMap:
        if (const auto* environment = CheckedEngineCast<RE::BSLightingShaderMaterialEnvmap>(&material))
        {
            return {.environmentMask = environment->envMaskTexture.get(),
                    .environment = includeEnvironment ? environment->envTexture.get() : nullptr};
        }
        break;
    case Feature::kMultilayerParallax:
        if (const auto* parallax = CheckedEngineCast<RE::BSLightingShaderMaterialMultiLayerParallax>(&material))
        {
            return {.environmentMask = parallax->envMaskTexture.get()};
        }
        break;
    case Feature::kLODLandNoise:
        if (const auto* terrain = CheckedEngineCast<RE::BSLightingShaderMaterialLODLandscape>(&material))
        {
            return {.terrainNoise = terrain->landscapeNoiseTexture.get()};
        }
        break;
    default:
        break;
    }
    return {};
}
} // namespace ws
