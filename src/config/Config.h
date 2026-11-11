// Define Windowsill's startup configuration and aperture profiles.
#pragma once
#include "core/PCH.h"
#include "config/Aperture.h"
#include "config/GlassSettings.h"

namespace ws
{
struct Config
{
    bool enabled{true};
    float captureRadius{30000}, doorRadius{2500}, captureSeconds{2}, paneRange{5000};
    float windowRevealDepth{128};
    unsigned maxDraws{12000}, maxPanes{96};
    unsigned maxRetainedMiB{1536};
    float brightness{1.0f}, leadCutoff{0.18f}, depthTolerance{0.00015f};
    bool diagnostics{false}, legacyTextureMask{false};
    bool mappingDiagnostics{true};
    std::filesystem::path mappingLogDirectory;
    unsigned autoApertures{1};
    unsigned anisotropy{16}, debugView{}, exteriorSampleScale{};
    GlassSettings glass;
    std::vector<ApertureProfile> apertures;
    float yawCorrection{}, interiorScale{1};
    // Only texture paths qualify; shape names alone can accidentally select an entire wall.
    std::vector<std::string> include{"window"};
    std::vector<std::string> exclude{"banner", "decal", "fxwindow"};
    // Read the startup INI and optional aperture profiles.
    void Load();
};
extern Config config;

} // namespace ws
