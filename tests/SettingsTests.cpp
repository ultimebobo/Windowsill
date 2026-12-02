// Verify menu presentation, the production settings store, and configuration change policies.
#include "TestSupport.h"
#include "config/SettingsStore.h"
#include "plugin/SettingsMenuHelp.h"
#include <Windows.h>
#include <fstream>
#include <map>
#include <set>

namespace
{
using namespace ws;
using test::Require;

struct SettingsFiles
{
    std::filesystem::path directory;
    std::filesystem::path base;
    std::filesystem::path user;

    // Give this test case its own INI paths, isolated from the game installation.
    explicit SettingsFiles(std::string_view name)
        : directory(std::filesystem::temp_directory_path() /
                    ("WindowsillSettingsTest-" + std::to_string(GetCurrentProcessId()) + "-" + std::string(name))),
          base(directory / "Windowsill.ini"), user(directory / "Windowsill.user.ini")
    {
        Require(std::filesystem::create_directory(directory), "could not create INI fixture directory");
    }

    // Remove the test's files and empty directory even when an assertion fails.
    ~SettingsFiles()
    {
        std::error_code error;
        std::filesystem::remove(base, error);
        std::filesystem::remove(user, error);
        std::filesystem::remove(directory, error);
    }
};

// List the shipped keys and verify each runtime property has exactly one menu descriptor.
void CheckMenuCoverage(const std::filesystem::path& ini)
{
    std::ifstream file(ini);
    Require(static_cast<bool>(file), "could not open the shipped INI");
    std::set<std::string> shipped;
    std::string line;
    while (std::getline(file, line))
    {
        const auto equals = line.find('=');
        if (!line.empty() && line.front() != ';' && equals != std::string::npos)
        {
            shipped.insert(line.substr(0, equals));
        }
    }
    Require(shipped.erase("PerformanceProfiling") == 1, "the startup-only profiling switch was missing");
    Require(GetPrivateProfileIntW(L"Windowsill", L"PerformanceProfiling", 1, ini.c_str()) == 0,
            "normal packages must leave timing collection disabled by default");
    const auto check = [&](const auto& settings)
    {
        for (const auto& setting : settings)
        {
            Require(shipped.erase(setting.key) == 1, setting.key);
            Require(setting.presentation.tooltip && *setting.presentation.tooltip,
                    "an INI setting was missing its menu tooltip");
        }
    };
    check(floatSettings);
    check(integerSettings);
    check(booleanSettings);
    check(textureSettings);
    check(glassSettings);
    Require(shipped.empty(), "a live INI property was missing from the menu");
}

// Verify the unit-bearing formats and attach inline guidance only to its relevant controls.
void CheckMenuPresentation()
{
    std::map<std::string_view, std::string_view> units{
        {"PaneRange", " units"}, {"CaptureRadius", " units"}, {"DoorRadius", " units"},
        {"CaptureSeconds", " s"}, {"YawCorrectionDegrees", " deg"}, {"MaxRetainedMiB", " MiB"},
        {"GlassDistortionPixels", " px"}, {"MaxDraws", " draws"}, {"MaxPanes", " panes"},
        {"Anisotropy", "x"}, {"Brightness", "x"}, {"InteriorScale", "x"},
    };
    std::set<std::string_view> hinted{
        "ExteriorSampleScale", "CaptureSeconds", "AutoApertures", "IncludeTextures", "DebugView", "MaxPanes",
    };
    const auto check = [&](const auto& settings)
    {
        for (const auto& setting : settings)
        {
            const auto unit = units.find(setting.key);
            if (unit != units.end())
            {
                Require(setting.presentation.format &&
                            std::string_view(setting.presentation.format).ends_with(unit->second),
                        setting.key);
                units.erase(unit);
            }
            if (setting.presentation.hint)
            {
                Require(hinted.erase(setting.key) == 1, "inline guidance belongs to a different control");
            }
        }
    };
    check(floatSettings);
    check(integerSettings);
    check(booleanSettings);
    check(textureSettings);
    check(glassSettings);
    Require(units.empty() && hinted.empty(), "a control was missing its units or inline guidance");
}

// Exercise the production widget order with and without a visible tooltip.
void CheckMenuHelpOrder()
{
    static std::vector<std::string_view> events;
    static bool hovered;
    const SettingsMenuHelp help{
        [](const char* text, const char*) { events.emplace_back(text); },
        [] { events.emplace_back("hover check"); return hovered; },
        [] { events.emplace_back("end tooltip"); },
    };
    const SettingPresentation presentation{"tooltip", nullptr, "inline hint"};
    const auto draw = [] { events.emplace_back("control"); return true; };

    events.clear();
    hovered = true;
    Require(help.Draw(presentation, draw), "drawing help swallowed a control edit");
    Require(events == std::vector<std::string_view>{"inline hint", "control", "hover check", "tooltip", "end tooltip"},
            "guidance was not drawn next to and attached to its control");

    events.clear();
    hovered = false;
    help.Draw(presentation, draw);
    Require(events == std::vector<std::string_view>{"inline hint", "control", "hover check"},
            "a tooltip appeared without a hover");

    events.clear();
    auto partialApi = help;
    partialApi.endTooltip = nullptr;
    partialApi.Draw(presentation, draw);
    Require(events == std::vector<std::string_view>{"inline hint", "control"},
            "an incomplete tooltip API interfered with the control");
}

// Exercise the same typed values and save/load path used by the menu and runtime.
void CheckRoundTrip()
{
    const SettingsFiles files("roundtrip");
    {
        std::ofstream ini(files.base);
        ini << "; user configuration\n[Windowsill]\nEnabled=0\nGlassTint=0.42\n"
               "IncludeTextures= Window, Glass ,\nExcludeTextures=\nPaneRange=999999\n"
               "LinearSceneColor=0.25\nBrightness=nan\n[Other]\nKeep=1\n";
    }
    SettingsStore store;
    store.Load(files.base);
    const auto initial = store.Read();
    Require(initial.current == initial.saved && !initial.compareGlass, "initial menu state differed from startup");
    Require(initial.current->paneRange == 20000 && initial.current->brightness == 1 &&
                initial.current->linearSceneColor && initial.current->glass.tint == 0.42f,
            "base INI values were not loaded and validated");
    Require(initial.current->include == TextureTerms{"window", "glass"} && initial.current->exclude.empty(),
            "texture terms were not normalized or a blank list was lost");

    auto edited = *initial.current;
    for (const auto& setting : floatSettings)
    {
        auto& value = edited.*setting.member;
        const float chosen = value == setting.minimum ? setting.maximum : setting.minimum;
        value = NormalizeSetting(setting, chosen, value);
    }
    for (const auto& setting : integerSettings)
    {
        auto& value = edited.*setting.member;
        const float chosen = value == setting.minimum ? setting.maximum : setting.minimum;
        value = NormalizeSetting(setting, chosen, value);
    }
    for (const auto& setting : booleanSettings)
    {
        auto& value = edited.*setting.member;
        value = !value;
    }
    for (const auto& setting : glassSettings)
    {
        edited.glass.*setting.value = setting.minimum;
    }
    edited.include.clear();
    edited.exclude = ParseTextureTerms(" FxWindow, verri\xC3\xA8" "re ");
    edited.depthTolerance = 0.00012345678f;
    store.Publish(edited, true);
    const auto preview = store.Read();
    Require(preview.EffectiveGlass() == initial.saved->glass && *preview.current == edited,
            "comparison did not keep the original view while retaining edits");
    Require(initial.current->paneRange == 20000 && !std::filesystem::exists(files.user),
            "a live edit modified the previous snapshot or wrote to disk before Save");

    Require(store.Save(), "save failed");
    Require(store.Read().EffectiveGlass() == edited.glass &&
                store.Read().saveStatus == SettingsSaveStatus::Saved,
            "the saved glass baseline or status did not advance");
    SettingsStore restarted;
    restarted.Load(files.base);
    const auto reloaded = restarted.Read();
    Require(*reloaded.current == edited && reloaded.current == reloaded.saved && !reloaded.compareGlass,
            "saved controls did not round-trip or the session comparison survived restart");
    std::ifstream base(files.base);
    const std::string content((std::istreambuf_iterator<char>(base)), {});
    Require(content.find("; user configuration") != std::string::npos &&
                content.find("Enabled=0") != std::string::npos && content.find("Keep=1") != std::string::npos,
            "saving rewrote the base INI");
}

// Restore every page's typed settings without touching other edits, saved values, or disk.
void CheckPageResets()
{
    const SettingsFiles files("page-resets");
    const std::string overrides = "[Windowsill]\nBrightness=1.75\nMaxDraws=4096\n"
                                  "IncludeTextures=glass,window\nDiagnostics=1\nGlassTint=0.42\n";
    {
        std::ofstream ini(files.base);
        ini << "[Windowsill]\nPaneRange=3500\nCaptureRadius=10000\nExcludeTextures=decoration\n";
        std::ofstream user(files.user);
        user << overrides;
    }
    SettingsStore store;
    store.Load(files.base);
    const auto initial = store.Read();
    auto edited = *initial.current;
    const auto changeNumbers = [&](const auto& settings)
    {
        for (const auto& setting : settings)
        {
            auto& value = edited.*setting.member;
            value = NormalizeSetting(setting, value == setting.minimum ? setting.maximum : setting.minimum, value);
        }
    };
    changeNumbers(floatSettings);
    changeNumbers(integerSettings);
    for (const auto& setting : booleanSettings)
    {
        edited.*setting.member = !(edited.*setting.member);
    }
    edited.include.clear();
    edited.exclude = {"different"};
    edited.glass.tint = 0.9f;

    for (const auto page : {SettingsPage::Rendering, SettingsPage::Capture,
                            SettingsPage::Discovery, SettingsPage::Diagnostics})
    {
        store.Publish(edited, true);
        const auto pending = store.Read();
        store.ResetPage(page);
        const auto reset = store.Read();
        const auto check = [&](const auto& settings)
        {
            for (const auto& setting : settings)
            {
                const auto& expected = setting.page == page ? *initial.saved : edited;
                Require((*reset.current).*setting.member == expected.*setting.member, setting.key);
            }
        };
        check(floatSettings);
        check(integerSettings);
        check(booleanSettings);
        check(textureSettings);
        Require(reset.current->glass == edited.glass && reset.compareGlass,
                "resetting another page changed glass edits or comparison mode");
        Require(reset.saved == initial.saved && *pending.current == edited &&
                    initial.current == initial.saved && reset.saveStatus == SettingsSaveStatus::Ready,
                "a page reset changed its baseline, previous snapshots, or reported a save");
        store.ResetPage(page);
        Require(store.Read().current == reset.current, "resetting an unchanged page republished settings");
    }
    {
        std::ifstream user(files.user);
        const std::string contents((std::istreambuf_iterator<char>(user)), {});
        Require(contents == overrides, "a page reset wrote to the saved INI");
    }

    store.Publish(edited, false);
    Require(store.Save(), "could not advance the reset baseline");
    auto pending = edited;
    pending.brightness = initial.saved->brightness;
    pending.captureRadius = initial.saved->captureRadius;
    store.Publish(pending, false);
    store.ResetPage(SettingsPage::Rendering);
    const auto reset = store.Read();
    Require(reset.current->brightness == edited.brightness &&
                reset.current->captureRadius == pending.captureRadius && !reset.compareGlass,
            "a page reset ignored the latest save or overwrote a later edit on another page");
}

// Keep unlimited panes as the shipped default and preserve explicit limits through load/save.
void CheckPaneLimit(const std::filesystem::path& shippedIni)
{
    Require(LiveSettings{}.maxPanes == 0, "default settings limited visible glass surfaces");
    SettingsStore shipped;
    shipped.Load(shippedIni);
    Require(shipped.Read().current->maxPanes == 0, "the shipped INI limited visible glass surfaces");

    const SettingsFiles files("pane-limit");
    {
        std::ofstream ini(files.base);
        ini << "[Windowsill]\nMaxPanes=96\n";
    }
    SettingsStore store;
    store.Load(files.base);
    Require(store.Read().current->maxPanes == 96, "an existing explicit pane budget was discarded");
    for (unsigned limit : {0u, 12u, 0u})
    {
        auto edited = *store.Read().current;
        edited.maxPanes = limit;
        store.Publish(edited, false);
        Require(store.Read().current->maxPanes == limit && store.Save(), "pane limit was clamped or could not be saved");
        store.Load(files.base);
        Require(store.Read().current->maxPanes == limit, "pane limit did not survive restart");
    }
}

// Verify edits remain active after a save failure and can be saved on retry.
void CheckFailedSave()
{
    const SettingsFiles files("failure");
    SettingsStore store;
    store.Load(files.base);
    auto edited = *store.Read().current;
    edited.debugView = 3;
    store.Publish(edited, false);
    Require(std::filesystem::create_directory(files.user), "could not block the destination file");
    Require(!store.Save(), "an unwritable path was reported as saved");
    const auto failed = store.Read();
    Require(failed.current->debugView == 3 && failed.saved->debugView == 0 &&
                failed.saveStatus == SettingsSaveStatus::Failed,
            "a failed save discarded edits, changed the baseline, or hid its status");
    Require(std::filesystem::remove(files.user) && store.Save(), "saving the live edit on retry failed");
    SettingsStore restarted;
    restarted.Load(files.base);
    Require(restarted.Read().current->debugView == 3, "retry did not persist the pending edit");
    restarted.Publish(LiveSettings{}, false);
    Require(restarted.Save(), "could not remove the override by returning to the base value");
    store.Load(files.base);
    Require(store.Read().current->debugView == 0, "a replaced override file retained the old value");
}

// Cover the production comparisons that schedule new capture and pane discovery.
void CheckCaptureChanges()
{
    const LiveSettings previous;
    auto updated = previous;
    updated.brightness = 1.5f;
    Require(!CaptureInputsChanged(previous, updated) && !DiscoveryInputsChanged(previous, updated),
            "an appearance edit invalidated captured scenery");
    updated.maxRetainedMiB = 512;
    Require(CaptureInputsChanged(previous, updated) && !DiscoveryInputsChanged(previous, updated),
            "a retention edit did not target the next outdoor capture");
    updated = previous;
    updated.exclude = {"decorative"};
    Require(CaptureInputsChanged(previous, updated) && DiscoveryInputsChanged(previous, updated),
            "a window filter edit did not refresh both sides of window discovery");
    updated = previous;
    updated.legacyTextureMask = true;
    Require(!CaptureInputsChanged(previous, updated) && DiscoveryInputsChanged(previous, updated),
            "a legacy mask toggle did not refresh the interior panes");
}

// Exercise the master switch through the same descriptors, snapshots, reset, and save path as the menu.
void CheckEnabledToggle()
{
    Require(LiveSettings{}.enabled, "Windowsill no longer starts enabled by default");
    const auto& toggle = booleanSettings.front();
    Require(std::string_view(toggle.key) == "Enabled" && toggle.member == &LiveSettings::enabled &&
                toggle.page == SettingsPage::Rendering,
            "the master switch is missing from the start of the Rendering controls");

    const SettingsFiles files("enabled-toggle");
    {
        std::ofstream ini(files.base);
        ini << "[Windowsill]\nEnabled=0\nBrightness=1.5\n";
    }
    SettingsStore store;
    store.Load(files.base);
    const auto disabled = store.Read();
    Require(!disabled.current->enabled, "Enabled=0 was not loaded into the live menu state");

    auto enabled = *disabled.current;
    enabled.*toggle.member = true;
    store.Publish(enabled, true);
    Require(store.Read().current->enabled && !disabled.current->enabled &&
                !store.Read().saved->enabled && !std::filesystem::exists(files.user),
            "a temporary toggle changed the saved baseline, an earlier snapshot, or disk");
    Require(!CaptureInputsChanged(*disabled.current, enabled) &&
                !DiscoveryInputsChanged(*disabled.current, enabled),
            "enabling Windowsill invalidated the retained scenery or pane selection");
    store.ResetPage(SettingsPage::Rendering);
    Require(!store.Read().current->enabled, "Rendering reset did not restore the saved master switch");
    store.Publish(enabled, true);
    Require(store.Read().current->enabled && store.Read().compareGlass,
            "saved-glass comparison interfered with the master switch");
    Require(store.Save(), "could not save the enabled master switch");

    SettingsStore restarted;
    restarted.Load(files.base);
    Require(restarted.Read().current->enabled && restarted.Read().current->brightness == 1.5f,
            "the enabled override did not survive restart or changed another setting");
    auto off = *restarted.Read().current;
    off.*toggle.member = false;
    restarted.Publish(off, false);
    Require(!restarted.Read().current->enabled && restarted.Save(), "could not switch off and save");
    store.Load(files.base);
    Require(!store.Read().current->enabled, "the disabled master switch did not survive restart");

    {
        std::ofstream ini(files.base);
        ini << "[Windowsill]\nEnabled=1\n";
        std::ofstream user(files.user);
        user << "[Windowsill]\nEnabled=0\n";
    }
    store.Load(files.base);
    Require(!store.Read().current->enabled, "a saved disabled override did not win over the base INI");
}

// Keep the new opacity independent, bounded, persistent, and included in saved-value comparisons.
void CheckStainedGlassOpacity()
{
    const SettingsFiles files("stained-opacity");
    {
        std::ofstream ini(files.base);
        ini << "[Windowsill]\nGlassOpacity=0.2\nStainedGlassOpacity=0.8\n";
    }
    SettingsStore store;
    store.Load(files.base);
    Require(store.Read().current->glass.opacity == 0.2f &&
                store.Read().current->glass.stainedGlassOpacity == 0.8f,
            "The two opacity settings did not load independently");
    auto edited = *store.Read().current;
    edited.glass.stainedGlassOpacity = 1;
    store.Publish(edited, false);
    Require(store.Read().EffectiveGlass().stainedGlassOpacity == 1 &&
                store.Read().EffectiveGlass().opacity == 0.2f,
            "Changing stained-glass opacity also changed ordinary opacity");
    Require(!CaptureInputsChanged(*store.Read().saved, *store.Read().current) &&
                !DiscoveryInputsChanged(*store.Read().saved, *store.Read().current),
            "An opacity edit required recapturing the scene");
    store.Publish(*store.Read().current, true);
    Require(store.Read().EffectiveGlass().stainedGlassOpacity == 0.8f,
            "Saved-value comparison omitted stained-glass opacity");
    store.Publish(*store.Read().current, false);
    Require(store.Save(), "Stained-glass opacity could not be saved");
    SettingsStore restarted;
    restarted.Load(files.base);
    Require(restarted.Read().current->glass.stainedGlassOpacity == 1 &&
                restarted.Read().current->glass.opacity == 0.2f,
            "Stained-glass opacity did not survive restart");
    const SettingsFiles bounds("stained-opacity-bounds");
    {
        std::ofstream ini(bounds.base);
        ini << "[Windowsill]\nGlassOpacity=0.2\nStainedGlassOpacity=-1\n";
        std::ofstream user(bounds.user);
        user << "[Windowsill]\nStainedGlassOpacity=1.5\n";
    }
    SettingsStore bounded;
    bounded.Load(bounds.base);
    Require(bounded.Read().EffectiveGlass().stainedGlassOpacity == 1 &&
                bounded.Read().EffectiveGlass().opacity == 0.2f,
            "Oversized stained-glass opacity escaped INI validation");
    std::filesystem::remove(bounds.user);
    bounded.Load(bounds.base);
    Require(bounded.Read().EffectiveGlass().stainedGlassOpacity == 0,
            "Negative stained-glass opacity escaped validation");
    const GlassSettings defaults;
    Require(defaults.stainedGlassOpacity > defaults.opacity,
            "Stained artwork no longer has a more opaque default than ordinary panes");
    const SettingsFiles legacy("stained-opacity-legacy");
    {
        std::ofstream ini(legacy.base);
        ini << "[Windowsill]\nGlassOpacity=0.2\n";
    }
    SettingsStore existingConfiguration;
    existingConfiguration.Load(legacy.base);
    Require(existingConfiguration.Read().current->glass.stainedGlassOpacity == defaults.stainedGlassOpacity &&
                existingConfiguration.Read().current->glass.opacity == 0.2f,
            "Existing INIs did not acquire the new default independently of their ordinary opacity");
}
} // namespace

// Run the settings regressions independently of Skyrim and its menu framework.
int main(int argc, char** argv)
{
    if (argc != 2)
    {
        return 1;
    }
    return test::Run({{"menu coverage", [&] { CheckMenuCoverage(argv[1]); }},
                      {"menu units and inline guidance", CheckMenuPresentation},
                      {"per-control tooltip order and fallback", CheckMenuHelpOrder},
                      {"live edits and restart persistence", CheckRoundTrip},
                      {"per-page reset to saved values", CheckPageResets},
                      {"unlimited and explicit pane limits", [&] { CheckPaneLimit(argv[1]); }},
                      {"save error and retry", CheckFailedSave},
                      {"live capture and discovery changes", CheckCaptureChanges},
                      {"live master switch and restart persistence", CheckEnabledToggle},
                      {"independent stained-glass opacity", CheckStainedGlassOpacity}});
}
