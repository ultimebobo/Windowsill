// Register Skyrim console controls and publish validated glass values to rendering.
#include "plugin/GlassTuning.h"
#include "config/SettingsStore.h"
#include "core/PCH.h"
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
    const auto configured = GameSettings().Read();
    for (std::size_t index = 0; index < names.size(); ++index)
    {
        const auto& setting = glassSettings[index];
        state.controls[index] = new RE::Setting(names[index], configured.current->glass.*setting.value);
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
    auto& store = GameSettings();
    const auto snapshot = store.Read();
    auto glass = snapshot.current->glass;
    for (std::size_t index = 0; index < glassSettings.size(); ++index)
    {
        const auto& setting = glassSettings[index];
        auto* control = state.controls[index];
        const float input = control->GetFloat();
        const float value = std::isfinite(input) ? std::clamp(input, setting.minimum, setting.maximum)
                                                : snapshot.saved->glass.*setting.value;
        if (value != input)
        {
            control->SetFloat(value);
        }
        glass.*setting.value = value;
    }
    const bool compare = state.comparison->GetInteger() != 0;
    if (glass != snapshot.current->glass || compare != snapshot.compareGlass)
    {
        auto edited = *snapshot.current;
        edited.glass = glass;
        store.Publish(std::move(edited), compare);
    }
}

// Apply one slider edit and publish it immediately for the next render.
void SetGlassValue(std::size_t index, float value)
{
    auto& store = GameSettings();
    const auto snapshot = store.Read();
    const auto& setting = glassSettings[index];
    auto edited = *snapshot.current;
    auto& current = edited.glass.*setting.value;
    current = std::isfinite(value) ? std::clamp(value, setting.minimum, setting.maximum) : current;
    if (auto* control = ProcessLifetime<GlassTuningState>().controls[index])
    {
        control->SetFloat(current);
    }
    store.Publish(std::move(edited), snapshot.compareGlass);
}

// Switch between the saved baseline and the session edits.
void CompareGlassWithIni(bool enabled)
{
    if (auto* control = ProcessLifetime<GlassTuningState>().comparison)
    {
        control->SetInteger(enabled ? 1 : 0);
    }
    auto& store = GameSettings();
    store.Publish(*store.Read().current, enabled);
}

// Copy all saved glass values back into the session controls.
void ResetGlassPreview()
{
    auto& state = ProcessLifetime<GlassTuningState>();
    auto& store = GameSettings();
    const auto snapshot = store.Read();
    if (state.comparison)
    {
        for (std::size_t index = 0; index < state.controls.size(); ++index)
        {
            state.controls[index]->SetFloat(snapshot.saved->glass.*glassSettings[index].value);
        }
        state.comparison->SetInteger(0);
    }
    auto edited = *snapshot.current;
    edited.glass = snapshot.saved->glass;
    store.Publish(std::move(edited), false);
}
} // namespace ws
