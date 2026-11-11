// Add the optional glass page through SKSE Menu Framework's exported widget API.
#include "plugin/GlassTuning.h"
#include "core/PCH.h"

namespace ws
{
namespace
{
// Export signatures are shared by the v2 and v3 framework APIs.
using AddSectionItem = void (*)(const char*, void(__stdcall*)());
using SliderFloat = bool (*)(const char*, float*, float, float, const char*, int);
using Checkbox = bool (*)(const char*, bool*);
using SmallButton = bool (*)(const char*);
using Text = void (*)(const char*, const char*);

struct MenuWidgets
{
    SliderFloat slider{};
    Checkbox checkbox{};
    SmallButton button{};
    Text text{};
};

MenuWidgets widgets;
const SKSE::TaskInterface* gameTasks{};

// Draw the latest preview and send edits to the game thread that owns the console controls.
void __stdcall DrawGlassMenu()
{
    auto preview = ReadGlassPreview();
    if (!preview)
    {
        return;
    }
    widgets.text("Preview changes last until Skyrim exits.", nullptr);
    if (widgets.checkbox("Compare with INI", &preview->compareWithIni))
    {
        gameTasks->AddTask([enabled = preview->compareWithIni] { CompareGlassWithIni(enabled); });
    }
    for (std::size_t index = 0; index < glassSettings.size(); ++index)
    {
        const auto& setting = glassSettings[index];
        auto& value = preview->values.*setting.value;
        if (widgets.slider(setting.key, &value, setting.minimum, setting.maximum, "%.3f", 0))
        {
            gameTasks->AddTask([index, value] { SetGlassValue(index, value); });
        }
    }
    if (widgets.button("Reset to INI values"))
    {
        gameTasks->AddTask(ResetGlassPreview);
    }
}
} // namespace

// Register a page only when the framework is loaded and every required export is available.
void RegisterGlassMenu()
{
    const auto framework = GetModuleHandleW(L"SKSEMenuFramework.dll");
    if (!framework)
    {
        return;
    }
    const auto addSectionItem = reinterpret_cast<AddSectionItem>(GetProcAddress(framework, "AddSectionItem"));
    widgets = {
        reinterpret_cast<SliderFloat>(GetProcAddress(framework, "igSliderFloat")),
        reinterpret_cast<Checkbox>(GetProcAddress(framework, "igCheckbox")),
        reinterpret_cast<SmallButton>(GetProcAddress(framework, "igSmallButton")),
        reinterpret_cast<Text>(GetProcAddress(framework, "igTextUnformatted")),
    };
    gameTasks = SKSE::GetTaskInterface();
    if (!addSectionItem || !widgets.slider || !widgets.checkbox || !widgets.button || !widgets.text ||
        !gameTasks)
    {
        spdlog::info("Windowsill glass menu unavailable: incompatible SKSE Menu Framework API "
                     "or no task interface");
        return;
    }
    addSectionItem("Windowsill/Glass", DrawGlassMenu);
    spdlog::info("Registered Windowsill glass page in SKSE Menu Framework");
}
} // namespace ws
