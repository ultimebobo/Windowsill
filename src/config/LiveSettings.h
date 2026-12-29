// Define the editable settings shared by the INI, menu, and runtime consumers.
#pragma once
#include "config/GlassSettings.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace ws
{
using TextureTerms = std::vector<std::string>;

struct LiveSettings
{
    bool enabled{true};
    float captureRadius{30000}, doorRadius{2500}, captureSeconds{2}, paneRange{5000};
    unsigned maxDraws{12000}, maxPanes{}, maxRetainedMiB{1536};
    float brightness{1.0f}, leadCutoff{0.18f}, depthTolerance{0.00015f};
    bool diagnostics{}, legacyTextureMask{}, linearSceneColor{}, mappingDiagnostics{true};
    unsigned autoApertures{1}, anisotropy{16}, debugView{}, exteriorSampleScale{};
    GlassSettings glass;
    float yawCorrectionDegrees{}, interiorScale{1};
    TextureTerms include{"window"};
    TextureTerms exclude{"banner", "decal", "fxwindow"};

    // Compare normalized settings so unchanged edits do not republish or write to disk.
    bool operator==(const LiveSettings&) const = default;
};

enum class SettingsPage { Rendering, Capture, Discovery, Diagnostics };

template <class T> struct LiveSetting
{
    SettingsPage page;
    const char* key;
    T LiveSettings::*member;
    SettingPresentation presentation;
    float minimum{}, maximum{1};
};

inline constexpr std::array floatSettings{
    LiveSetting<float>{SettingsPage::Rendering, "PaneRange", &LiveSettings::paneRange,
                       {"Maximum distance from the player to draw a placed window pane, in Skyrim units.",
                        "%.0f units"}, 256, 20000},
    LiveSetting<float>{SettingsPage::Rendering, "Brightness", &LiveSettings::brightness,
                       {"Brightness multiplier for the exterior view. 1x is neutral.", "%.3fx"}, 0.05f, 3},
    LiveSetting<float>{SettingsPage::Rendering, "DepthTolerance", &LiveSettings::depthTolerance,
                       {"Maximum difference between the pane and game depth samples, in normalized depth.\n"
                        "A separate 0.25 game-unit plane-distance cap protects nearby trim and panes.",
                        "%.6f"}, 0.000001f, 0.005f},
    LiveSetting<float>{SettingsPage::Capture, "CaptureRadius", &LiveSettings::captureRadius,
                       {"Radius around the player used to capture loaded exterior geometry, in Skyrim units.",
                        "%.0f units"}, 2048, 50000},
    LiveSetting<float>{SettingsPage::Capture, "DoorRadius", &LiveSettings::doorRadius,
                       {"Search radius for exterior doors that link to interiors, in Skyrim units.", "%.0f units"},
                       256, 8192},
    LiveSetting<float>{SettingsPage::Capture, "CaptureSeconds", &LiveSettings::captureSeconds,
                       {"Minimum time between scenery captures while the player is outdoors.", "%.2f s",
                        "Capture changes apply at the next outdoor capture."}, 0.5f, 60},
    LiveSetting<float>{SettingsPage::Discovery, "LeadCutoff", &LiveSettings::leadCutoff,
                       {"Brightness threshold for the legacy mask. Higher values classify more of the\n"
                        "original texture as opaque leading. Applies when LegacyTextureMask is in use."}, 0, 0.9f},
    LiveSetting<float>{SettingsPage::Discovery, "YawCorrectionDegrees", &LiveSettings::yawCorrectionDegrees,
                       {"Horizontal rotation added to the entrance-based window alignment.", "%.3f deg"}, -180, 180},
    LiveSetting<float>{SettingsPage::Discovery, "InteriorScale", &LiveSettings::interiorScale,
                       {"Scale multiplier for entrance-based alignment. Paired openings fit their own scale.",
                        "%.3fx"}, 0.25f, 4},
};
inline constexpr std::array integerSettings{
    LiveSetting<unsigned>{SettingsPage::Rendering, "MaxPanes", &LiveSettings::maxPanes,
                          {"Maximum number of visible glass surfaces drawn per frame. 0 draws all in-view surfaces.\n"
                           "A positive limit can leave windows opaque in dense interiors. Placement considers all eligible panes.",
                           "%d panes", "0 All visible panes"}, 0, 256},
    LiveSetting<unsigned>{SettingsPage::Rendering, "Anisotropy", &LiveSettings::anisotropy,
                          {"Texture filtering level for surfaces seen at oblique angles.", "%dx"}, 1, 16},
    LiveSetting<unsigned>{SettingsPage::Rendering, "ExteriorSampleScale", &LiveSettings::exteriorSampleScale,
                          {"Four samples per pixel double each render target dimension where supported.\n"
                           "Automatic uses four samples up to a 1920 x 1080 pixel budget and native above it.",
                           nullptr, "0 Automatic   1 Native   2 Four samples per pixel"}, 0, 2},
    LiveSetting<unsigned>{SettingsPage::Capture, "MaxDraws", &LiveSettings::maxDraws,
                          {"Maximum number of geometry draws kept in the exterior snapshot.", "%d draws"},
                          128, 20000},
    LiveSetting<unsigned>{SettingsPage::Capture, "MaxRetainedMiB", &LiveSettings::maxRetainedMiB,
                          {"Approximate GPU memory budget for captured scenery, in mebibytes.\n"
                           "Building surfaces can use simpler materials when memory is tight.\n"
                           "Attached details require their captured building shell to fit.\n"
                           "Shared buffers and textures count once. Render targets and shadows are separate.",
                           "%d MiB"}, 64, 4096},
    LiveSetting<unsigned>{SettingsPage::Discovery, "AutoApertures", &LiveSettings::autoApertures,
                          {"Generate glass masks from loaded textures. Matching scoped and empty masks take precedence.\n"
                           "Go outdoors and return to refresh exterior window matching.", nullptr,
                           "0 Profiles only   1 Fill gaps   2 Also rebuild general masks"}, 0, 2},
    LiveSetting<unsigned>{SettingsPage::Diagnostics, "DebugView", &LiveSettings::debugView,
                          {"Use coverage to inspect the glass mask, UVs to inspect the texture mapping,\n"
                           "or exterior to inspect the view before glass shading.", nullptr,
                           "0 Normal   1 Coverage   2 Transformed UVs   3 Exterior"}, 0, 3},
};
inline constexpr std::array booleanSettings{
    LiveSetting<bool>{SettingsPage::Rendering, "Enabled", &LiveSettings::enabled,
                      {"Turn Windowsill capture and rendering on or off immediately for performance comparisons.\n"
                       "The completed exterior snapshot is kept so you can switch back on indoors.\n"
                       "If no snapshot has been captured, go outdoors and return after enabling."}},
    LiveSetting<bool>{SettingsPage::Rendering, "LinearSceneColor", &LiveSettings::linearSceneColor,
                      {"Enable if your lighting setup stores linear RGB in Skyrim's main scene buffer."}},
    LiveSetting<bool>{SettingsPage::Discovery, "LegacyTextureMask", &LiveSettings::legacyTextureMask,
                      {"Allow the legacy brightness-based mask for diagnostics with AutoApertures set to 0."}},
    LiveSetting<bool>{SettingsPage::Diagnostics, "Diagnostics", &LiveSettings::diagnostics,
                      {"Write detailed capture, material, and window placement messages to Windowsill.log.\n"
                       "Enable while viewing an affected window to record that view for offline analysis."}},
    LiveSetting<bool>{SettingsPage::Diagnostics, "MappingDiagnostics", &LiveSettings::mappingDiagnostics,
                      {"Write window geometry and matching details to Windowsill-mapping-<cell>.json beside the log."}},
};
inline constexpr std::array textureSettings{
    LiveSetting<TextureTerms>{SettingsPage::Discovery, "IncludeTextures", &LiveSettings::include,
                              {"Case-insensitive terms that identify unprofiled windows by diffuse texture path.\n"
                               "Go outdoors and return to refresh exterior window matching.", nullptr,
                               "Separate terms with commas and press Enter to apply each list."}},
    LiveSetting<TextureTerms>{SettingsPage::Discovery, "ExcludeTextures", &LiveSettings::exclude,
                              {"Case-insensitive terms that exclude diffuse texture paths, including profile matches.\n"
                               "Go outdoors and return to refresh exterior window matching."}},
};

// Clamp a numeric value from either the INI or a widget to the setting's supported range.
template <class T> T NormalizeSetting(const LiveSetting<T>& setting, float value, T fallback)
{
    return std::isfinite(value) ? static_cast<T>(std::clamp(value, setting.minimum, setting.maximum))
                                : fallback;
}

// Read a comma-separated, case-insensitive texture filter list.
TextureTerms ParseTextureTerms(std::string_view input);

// Format the filter list for editing or persistence.
std::string JoinTextureTerms(const TextureTerms& terms);

// Detect edits that should trigger a new exterior snapshot when outdoors.
bool CaptureInputsChanged(const LiveSettings& previous, const LiveSettings& updated);

// Detect edits that should immediately rediscover the current room's panes.
bool DiscoveryInputsChanged(const LiveSettings& previous, const LiveSettings& updated);
} // namespace ws
