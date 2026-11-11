// Define the glass values and ranges shared by the INI, console, and sliders.
#pragma once
#include <array>

namespace ws
{
struct GlassSettings
{
    float tint{0.65f};
    float opacity{0.35f};
    float transmission{0.96f};
    float reflection{0.25f};
    float roughness{0.18f};
    float normalStrength{0.15f};
    float distortionPixels{0.4f};
};

struct GlassSetting
{
    const char* key;
    float GlassSettings::*value;
    float minimum;
    float maximum;
};

inline constexpr std::array glassSettings{
    GlassSetting{"GlassTint", &GlassSettings::tint, 0, 1},
    GlassSetting{"GlassOpacity", &GlassSettings::opacity, 0, 1},
    GlassSetting{"GlassTransmission", &GlassSettings::transmission, 0.5f, 1},
    GlassSetting{"GlassReflection", &GlassSettings::reflection, 0, 1},
    GlassSetting{"GlassRoughness", &GlassSettings::roughness, 0, 1},
    GlassSetting{"GlassNormalStrength", &GlassSettings::normalStrength, 0, 1},
    GlassSetting{"GlassDistortionPixels", &GlassSettings::distortionPixels, 0, 3},
};
} // namespace ws
