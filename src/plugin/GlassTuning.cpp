// Register Skyrim console controls and publish validated glass values to rendering.
#include "plugin/GlassTuning.h"
#include "config/Config.h"
#include "core/ProcessLifetime.h"

namespace ws
{
namespace
{
struct GlassTuningState
{
    // The engine settings are accessed only on the game thread.
    std::array<RE::Setting*, glassSettings.size()> controls{};
    RE::Setting* comparison{};
    std::mutex previewMutex;
    std::optional<GlassPreview> preview;
};
constexpr auto comparisonKey = "iWindowsillGlassCompare";
} // namespace

// Register process-lifetime game settings after the engine has loaded its data.
bool RegisterGlassConsole()
{
    auto& state = ProcessLifetime<GlassTuningState>();
    if (state.comparison)
    {
        return true;
    }
    auto* collection = RE::GameSettingCollection::GetSingleton();
    if (!collection)
    {
        spdlog::warn("Windowsill glass controls unavailable: no game settings collection");
        return false;
    }
    std::array<std::string, glassSettings.size()> names;
    for (std::size_t index = 0; index < names.size(); ++index)
    {
        names[index] = std::string("fWindowsill") + glassSettings[index].key;
        if (collection->GetSetting(names[index].c_str()))
        {
            spdlog::warn("Windowsill glass controls unavailable: {} already registered", names[index]);
            return false;
        }
    }
    if (collection->GetSetting(comparisonKey))
    {
        spdlog::warn("Windowsill glass controls unavailable: {} already registered", comparisonKey);
        return false;
    }
    for (std::size_t index = 0; index < names.size(); ++index)
    {
        const auto& setting = glassSettings[index];
        state.controls[index] = new RE::Setting(names[index], config.glass.*setting.value);
        collection->InsertSetting(state.controls[index]);
    }
    state.comparison = new RE::Setting(comparisonKey, std::int32_t{0});
    collection->InsertSetting(state.comparison);
    RefreshGlassPreview();
    spdlog::info("Registered Windowsill glass controls for setgs and getgs");
    return true;
}

// Clamp console input and publish one consistent snapshot for each frame.
void RefreshGlassPreview()
{
    auto& state = ProcessLifetime<GlassTuningState>();
    if (!state.comparison)
    {
        return;
    }
    GlassPreview preview;
    preview.compareWithIni = state.comparison->GetInteger() != 0;
    for (std::size_t index = 0; index < glassSettings.size(); ++index)
    {
        const auto& setting = glassSettings[index];
        auto* control = state.controls[index];
        const float input = control->GetFloat();
        const float value = std::isfinite(input) ? std::clamp(input, setting.minimum, setting.maximum)
                                                : config.glass.*setting.value;
        if (value != input)
        {
            control->SetFloat(value);
        }
        preview.values.*setting.value = value;
    }
    const std::scoped_lock lock(state.previewMutex);
    state.preview = preview;
}

// Read the whole preview without touching Skyrim's settings from the render thread.
std::optional<GlassPreview> ReadGlassPreview()
{
    auto& state = ProcessLifetime<GlassTuningState>();
    const std::scoped_lock lock(state.previewMutex);
    return state.preview;
}

// Apply one slider edit and publish it immediately for the next render.
void SetGlassValue(std::size_t index, float value)
{
    ProcessLifetime<GlassTuningState>().controls[index]->SetFloat(value);
    RefreshGlassPreview();
}

// Switch between the INI baseline and the session edits.
void CompareGlassWithIni(bool enabled)
{
    ProcessLifetime<GlassTuningState>().comparison->SetInteger(enabled ? 1 : 0);
    RefreshGlassPreview();
}

// Copy all startup values back into the session controls.
void ResetGlassPreview()
{
    auto& state = ProcessLifetime<GlassTuningState>();
    for (std::size_t index = 0; index < glassSettings.size(); ++index)
    {
        state.controls[index]->SetFloat(config.glass.*glassSettings[index].value);
    }
    CompareGlassWithIni(false);
}
} // namespace ws
