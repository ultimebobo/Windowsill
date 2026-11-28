// Add optional live settings pages with save and per-page reset controls through the widget API.
#include "plugin/GlassTuning.h"
#include "config/SettingsStore.h"
#include "core/PCH.h"
#include "plugin/SettingsMenuHelp.h"

namespace ws
{
namespace
{
struct ImGuiInputTextCallbackData;

// These widget signatures are shared by the framework's v2 and v3 APIs.
using AddSectionItem = void (*)(const char*, void(__stdcall*)());
using SliderFloat = bool (*)(const char*, float*, float, float, const char*, int);
using SliderInt = bool (*)(const char*, int*, int, int, const char*, int);
using Checkbox = bool (*)(const char*, bool*);
using InputText = bool (*)(const char*, char*, std::size_t, int, int (*)(ImGuiInputTextCallbackData*), void*);
using SmallButton = bool (*)(const char*);

struct MenuWidgets
{
    SliderFloat sliderFloat{};
    SliderInt sliderInt{};
    Checkbox checkbox{};
    InputText inputText{};
    SmallButton button{};
    SettingsMenuHelp help;
};

MenuWidgets widgets;
const SKSE::TaskInterface* gameTasks{};

// Put the save after preceding edit tasks and show its result on every page.
void DrawSave(const SettingsSnapshot& snapshot)
{
    if (widgets.help.Draw({"Keep all pending Windowsill edits after restarting Skyrim."},
                          [] { return widgets.button("Save settings"); }))
    {
        gameTasks->AddTask([]
        {
            RefreshGlassPreview();
            if (!GameSettings().Save())
            {
                spdlog::warn("Could not save Windowsill.user.ini");
            }
        });
    }
    if (snapshot.saveStatus == SettingsSaveStatus::Failed)
    {
        widgets.help.text("Could not write Windowsill.user.ini. Retry to keep your changes.", nullptr);
    }
    else if (*snapshot.current != *snapshot.saved)
    {
        widgets.help.text("Save settings to keep these changes after restarting Skyrim.", nullptr);
    }
    else if (snapshot.saveStatus == SettingsSaveStatus::Saved)
    {
        widgets.help.text("Settings are saved.", nullptr);
    }
}

// Merge an individual edit into the latest state so queued widgets cannot overwrite each other.
template <class T> void QueueEdit(T LiveSettings::*member, T value)
{
    gameTasks->AddTask([member, value = std::move(value)]
    {
        auto& store = GameSettings();
        const auto snapshot = store.Read();
        auto edited = *snapshot.current;
        edited.*member = value;
        store.Publish(std::move(edited), snapshot.compareGlass);
    });
}

// Draw a float slider with the setting's precision, units, and help text.
bool DrawFloatSlider(const char* key, float& value, float minimum, float maximum,
                     const SettingPresentation& presentation)
{
    return widgets.help.Draw(presentation, [&]
    {
        return widgets.sliderFloat(key, &value, minimum, maximum,
                                   presentation.format ? presentation.format : "%.3f", 0);
    });
}

// Draw a floating-point INI setting with its supported range and precision.
void DrawSetting(const LiveSetting<float>& setting, float value)
{
    const auto previous = value;
    if (DrawFloatSlider(setting.key, value, setting.minimum, setting.maximum, setting.presentation))
    {
        QueueEdit(setting.member, NormalizeSetting(setting, value, previous));
    }
}

// Draw a whole-number INI setting without coercing it to a float slider.
void DrawSetting(const LiveSetting<unsigned>& setting, unsigned value)
{
    auto input = static_cast<int>(value);
    const auto format = setting.presentation.format ? setting.presentation.format : "%d";
    const bool changed = widgets.help.Draw(setting.presentation, [&]
    {
        return widgets.sliderInt(setting.key, &input, static_cast<int>(setting.minimum),
                                 static_cast<int>(setting.maximum), format, 0);
    });
    if (changed)
    {
        QueueEdit(setting.member, NormalizeSetting(setting, static_cast<float>(input), value));
    }
}

// Draw an INI toggle initialized from the current runtime snapshot.
void DrawSetting(const LiveSetting<bool>& setting, bool value)
{
    if (widgets.help.Draw(setting.presentation, [&] { return widgets.checkbox(setting.key, &value); }))
    {
        QueueEdit(setting.member, value);
    }
}

// Commit a complete comma-separated filter on Enter to avoid rediscovery on every keystroke.
void DrawSetting(const LiveSetting<TextureTerms>& setting, const TextureTerms& terms)
{
    constexpr int enterReturnsTrue = 1 << 6;
    const auto text = JoinTextureTerms(terms);
    std::vector<char> buffer(std::max<std::size_t>(4096, text.size() + 1));
    std::copy(text.begin(), text.end(), buffer.begin());
    const bool changed = widgets.help.Draw(setting.presentation, [&]
    {
        return widgets.inputText(setting.key, buffer.data(), buffer.size(), enterReturnsTrue, nullptr, nullptr);
    });
    if (changed)
    {
        QueueEdit(setting.member, ParseTextureTerms(buffer.data()));
    }
}

// Draw just the settings belonging to this page.
template <SettingsPage Page, class Settings>
void DrawSettings(const Settings& settings, const LiveSettings& values)
{
    for (const auto& setting : settings)
    {
        if (setting.page == Page)
        {
            DrawSetting(setting, values.*setting.member);
        }
    }
}

// Draw the live configuration from a consistent snapshot and enqueue edits on the game thread.
template <SettingsPage Page> void __stdcall DrawSettingsPage()
{
    const auto snapshot = GameSettings().Read();
    DrawSettings<Page>(floatSettings, *snapshot.current);
    DrawSettings<Page>(booleanSettings, *snapshot.current);
    DrawSettings<Page>(integerSettings, *snapshot.current);
    DrawSettings<Page>(textureSettings, *snapshot.current);
    if (widgets.help.Draw({"Discard pending edits on this page and return to its saved values."},
                          [] { return widgets.button("Reset to saved values"); }))
    {
        gameTasks->AddTask([] { GameSettings().ResetPage(Page); });
    }
    DrawSave(snapshot);
}

// Draw and compare glass values while keeping the existing Skyrim console controls in sync.
void __stdcall DrawGlassMenu()
{
    const auto snapshot = GameSettings().Read();
    auto compare = snapshot.compareGlass;
    if (widgets.help.Draw({"Show the saved glass appearance while holding your current edits."},
                          [&] { return widgets.checkbox("Compare with saved glass values", &compare); }))
    {
        gameTasks->AddTask([compare] { CompareGlassWithIni(compare); });
    }
    for (std::size_t index = 0; index < glassSettings.size(); ++index)
    {
        const auto& setting = glassSettings[index];
        auto value = snapshot.current->glass.*setting.value;
        if (DrawFloatSlider(setting.key, value, setting.minimum, setting.maximum, setting.presentation))
        {
            gameTasks->AddTask([index, value] { SetGlassValue(index, value); });
        }
    }
    if (widgets.help.Draw({"Discard pending glass edits and return to the saved appearance."},
                          [] { return widgets.button("Reset to saved glass values"); }))
    {
        gameTasks->AddTask(ResetGlassPreview);
    }
    DrawSave(snapshot);
}
} // namespace

// Register pages only when the framework and all needed exports are available.
void RegisterSettingsMenu()
{
    const auto framework = GetModuleHandleW(L"SKSEMenuFramework.dll");
    if (!framework)
    {
        return;
    }
    const auto addSectionItem = reinterpret_cast<AddSectionItem>(GetProcAddress(framework, "AddSectionItem"));
    widgets = {
        reinterpret_cast<SliderFloat>(GetProcAddress(framework, "igSliderFloat")),
        reinterpret_cast<SliderInt>(GetProcAddress(framework, "igSliderInt")),
        reinterpret_cast<Checkbox>(GetProcAddress(framework, "igCheckbox")),
        reinterpret_cast<InputText>(GetProcAddress(framework, "igInputText")),
        reinterpret_cast<SmallButton>(GetProcAddress(framework, "igSmallButton")),
        {
            reinterpret_cast<decltype(SettingsMenuHelp::text)>(GetProcAddress(framework, "igTextUnformatted")),
            reinterpret_cast<decltype(SettingsMenuHelp::beginItemTooltip)>(GetProcAddress(framework, "igBeginItemTooltip")),
            reinterpret_cast<decltype(SettingsMenuHelp::endTooltip)>(GetProcAddress(framework, "igEndTooltip")),
        },
    };
    gameTasks = SKSE::GetTaskInterface();
    if (!addSectionItem || !widgets.sliderFloat || !widgets.sliderInt || !widgets.checkbox ||
        !widgets.inputText || !widgets.button || !widgets.help.text || !gameTasks)
    {
        spdlog::info("Windowsill settings menu unavailable: incompatible framework API or no task interface");
        return;
    }
    addSectionItem("Windowsill/Glass", DrawGlassMenu);
    addSectionItem("Windowsill/Rendering", DrawSettingsPage<SettingsPage::Rendering>);
    addSectionItem("Windowsill/Capture", DrawSettingsPage<SettingsPage::Capture>);
    addSectionItem("Windowsill/Discovery", DrawSettingsPage<SettingsPage::Discovery>);
    addSectionItem("Windowsill/Diagnostics", DrawSettingsPage<SettingsPage::Diagnostics>);
    spdlog::info("Registered Windowsill settings pages");
}
} // namespace ws
