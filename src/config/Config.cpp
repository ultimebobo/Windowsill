// Load Windowsill's startup settings and optional aperture profiles.
#include "config/Config.h"
#include "config/SettingsStore.h"

namespace ws
{
Config config;

// Load startup settings and layer the saved menu values over the base INI.
void Config::Load()
{
    const auto path = std::filesystem::absolute(L"Data/SKSE/Plugins/Windowsill.ini");
    wchar_t buffer[64]{};
    GetPrivateProfileStringW(L"Windowsill", L"Enabled", L"1", buffer, 64, path.c_str());
    wchar_t* end{};
    const auto value = std::wcstof(buffer, &end);
    enabled = end == buffer || !std::isfinite(value) || value > 0;

    auto& store = GameSettings();
    store.Load(path);
    static_cast<LiveSettings&>(*this) = *store.Read().current;

    try
    {
        std::ifstream profiles(path.parent_path() / L"Windowsill.apertures");
        if (profiles)
        {
            apertures = ReadApertures(profiles);
        }
        else
        {
            spdlog::info("Windowsill.apertures absent: texture-based apertures={}", autoApertures);
        }
    }
    catch (const std::exception& e)
    {
        apertures.clear();
        spdlog::error("Aperture profiles rejected: {}", e.what());
    }
    spdlog::info("Settings: Enabled={}, texture-based apertures={}, aperture overrides={}, legacy mask={}, "
                 "anisotropy={}, diagnostics={}, mapping snapshots={}",
                 enabled, autoApertures, apertures.size(), legacyTextureMask, anisotropy, diagnostics,
                 mappingDiagnostics);
}
} // namespace ws
