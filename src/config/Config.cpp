// Load Windowsill's startup settings and optional aperture profiles.
#include "config/Config.h"
#include "core/AssetPath.h"

namespace ws
{
Config config;
namespace
{
// Normalize texture filter terms for case-insensitive matching.
std::string Lowercase(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}
// Read and normalize a comma-separated texture filter list.
std::vector<std::string> Terms(const wchar_t* key, const std::vector<std::string>& defaults,
                               const std::wstring& path)
{
    std::wstring initial;
    for (const auto& t : defaults)
    {
        if (!initial.empty())
        {
            initial += L',';
        }
        initial += std::wstring(t.begin(), t.end());
    }
    wchar_t buffer[4096]{};
    GetPrivateProfileStringW(L"Windowsill", key, initial.c_str(), buffer, 4096, path.c_str());
    std::vector<std::string> result;
    std::wstring input(buffer);
    size_t p = 0;
    while (p < input.size())
    {
        auto end = input.find(L',', p);
        if (end == std::wstring::npos)
        {
            end = input.size();
        }
        auto s = input.substr(p, end - p);
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0,
                                              nullptr, nullptr);
        std::string t(static_cast<size_t>(bytes), '\0');
        if (bytes)
        {
            WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), t.data(), bytes, nullptr,
                                nullptr);
        }
        t.erase(0, t.find_first_not_of(" \t"));
        auto last = t.find_last_not_of(" \t");
        if (last != std::string::npos)
        {
            t.resize(last + 1);
        }
        if (!t.empty())
        {
            result.push_back(Lowercase(t));
        }
        p = end + 1;
    }
    return result;
}
} // namespace
// Load numeric settings, texture filters, and aperture overrides.
void Config::Load()
{
    auto path = std::filesystem::absolute(L"Data/SKSE/Plugins/Windowsill.ini").wstring();
    auto read = [&](const wchar_t* key, float current, float lo, float hi)
    {
        wchar_t buf[64]{};
        auto fallback = std::to_wstring(current);
        GetPrivateProfileStringW(L"Windowsill", key, fallback.c_str(), buf, 64, path.c_str());
        wchar_t* end{};
        auto f = std::wcstof(buf, &end);
        return end != buf && std::isfinite(f) ? std::clamp(f, lo, hi) : current;
    };
    enabled = read(L"Enabled", 1, 0, 1) > 0;
    captureRadius = read(L"CaptureRadius", captureRadius, 2048, 50000);
    doorRadius = read(L"DoorRadius", doorRadius, 256, 8192);
    captureSeconds = read(L"CaptureSeconds", captureSeconds, 0.5f, 60);
    paneRange = read(L"PaneRange", paneRange, 256, 20000);
    windowRevealDepth = read(L"WindowRevealDepth", windowRevealDepth, 0, 512);
    maxDraws = static_cast<unsigned>(read(L"MaxDraws", static_cast<float>(maxDraws), 128, 20000));
    maxPanes = static_cast<unsigned>(read(L"MaxPanes", static_cast<float>(maxPanes), 1, 256));
    maxRetainedMiB =
        static_cast<unsigned>(read(L"MaxRetainedMiB", static_cast<float>(maxRetainedMiB), 64, 4096));
    brightness = read(L"Brightness", brightness, 0.05f, 3);
    leadCutoff = read(L"LeadCutoff", leadCutoff, 0, 0.9f);
    depthTolerance = read(L"DepthTolerance", depthTolerance, 0.000001f, 0.005f);
    yawCorrection = read(L"YawCorrectionDegrees", 0, -180, 180) * 3.14159265f / 180;
    interiorScale = read(L"InteriorScale", 1, 0.25f, 4);
    include = Terms(L"IncludeTextures", include, path);
    exclude = Terms(L"ExcludeTextures", exclude, path);
    diagnostics = read(L"Diagnostics", 0, 0, 1) > 0;
    mappingDiagnostics = read(L"MappingDiagnostics", 1, 0, 1) > 0;
    legacyTextureMask = read(L"LegacyTextureMask", 0, 0, 1) > 0;
    autoApertures = static_cast<unsigned>(read(L"AutoApertures", 1, 0, 2));
    anisotropy = static_cast<unsigned>(read(L"Anisotropy", 16, 1, 16));
    exteriorSampleScale = static_cast<unsigned>(read(L"ExteriorSampleScale", 0, 0, 2));
    debugView = static_cast<unsigned>(read(L"DebugView", 0, 0, 3));
    for (const auto& setting : glassSettings)
    {
        const std::string_view key = setting.key;
        const std::wstring iniKey(key.begin(), key.end());
        auto& value = glass.*setting.value;
        value = read(iniKey.c_str(), value, setting.minimum, setting.maximum);
    }
    try
    {
        std::ifstream profiles(std::filesystem::path(path).parent_path() / L"Windowsill.apertures");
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
