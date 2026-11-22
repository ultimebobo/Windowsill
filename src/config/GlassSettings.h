// Define the glass values, ranges, and presentation shared by the INI, console, and menu.
#pragma once
#include "config/SettingPresentation.h"
#include <array>

namespace ws
{
struct GlassSettings
{
    float tint{0.65f};
    float opacity{0.35f};
    float stainedGlassOpacity{0.75f};
    float transmission{0.96f};
    float reflection{0.25f};
    float roughness{0.18f};
    float normalStrength{0.15f};
    float distortionPixels{0.4f};

    // Compare the complete set of glass controls.
    bool operator==(const GlassSettings&) const = default;
};

struct GlassSetting
{
    const char* key;
    float GlassSettings::*value;
    float minimum;
    float maximum;
    SettingPresentation presentation;
};

inline constexpr std::array glassSettings{
    GlassSetting{"GlassTint", &GlassSettings::tint, 0, 1,
                 {"Amount of the original glass color and surface variation applied to the view.\n"
                  "0 leaves the exterior color alone. 1 applies the full tint."}},
    GlassSetting{"GlassOpacity", &GlassSettings::opacity, 0, 1,
                 {"Fraction of ordinary rendered glass retained over the exterior.\n"
                  "0 shows the exterior through the opening. 1 keeps the original glass."}},
    GlassSetting{"StainedGlassOpacity", &GlassSettings::stainedGlassOpacity, 0, 1,
                 {"Fraction of stained-glass artwork retained over the exterior.\n"
                  "0 shows the exterior through the opening. 1 keeps the original artwork."}},
    GlassSetting{"GlassTransmission", &GlassSettings::transmission, 0.5f, 1,
                 {"Fraction of exterior light that passes through the glass.\n"
                  "1 keeps full brightness before tint and reflections."}},
    GlassSetting{"GlassReflection", &GlassSettings::reflection, 0, 1,
                 {"Strength of the glass reflection. Reflections grow at grazing angles.\n"
                  "0 disables the reflection."}},
    GlassSetting{"GlassRoughness", &GlassSettings::roughness, 0, 1,
                 {"Blur of the reflected image when the material has an environment map.\n"
                  "0 is sharp. Higher values are softer."}},
    GlassSetting{"GlassNormalStrength", &GlassSettings::normalStrength, 0, 1,
                 {"Influence of the glass normal map on reflection and distortion.\n"
                  "0 uses the flat surface normal."}},
    GlassSetting{"GlassDistortionPixels", &GlassSettings::distortionPixels, 0, 3,
                 {"How far the glass can shift the exterior image in scene pixels.\n"
                  "0 disables the shift.", "%.3f px"}},
};
} // namespace ws
