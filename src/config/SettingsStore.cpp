// Load, reset, and publish live settings, saving menu overrides as a separate INI.
#include "config/SettingsStore.h"
#include "core/ProcessLifetime.h"
#include <Windows.h>
#include <cctype>
#include <charconv>
#include <cwchar>
#include <fstream>
#include <type_traits>

namespace ws
{
namespace
{
constexpr auto section = L"Windowsill";

// Widen the ASCII keys and formatted numbers used in the INI.
std::wstring WidenAscii(std::string_view text)
{
    return {text.begin(), text.end()};
}

// Convert a Win32 INI value to the UTF-8 used by the texture filters and menu.
std::string ToUtf8(std::wstring_view text)
{
    const auto length = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    std::string result(bytes, '\0');
    if (bytes)
    {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), bytes, nullptr, nullptr);
    }
    return result;
}

// Convert a texture filter to the UTF-16 encoding of the menu INI.
std::wstring ToWide(std::string_view text)
{
    const auto length = static_cast<int>(text.size());
    const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    std::wstring result(units, L'\0');
    if (units)
    {
        MultiByteToWideChar(CP_UTF8, 0, text.data(), length, result.data(), units);
    }
    return result;
}

// Read an INI value while preserving the distinction between a missing and an empty list.
std::wstring ReadValue(const std::filesystem::path& path, const char* key, const wchar_t* fallback = L"")
{
    const auto wideKey = WidenAscii(key);
    std::wstring buffer(4096, L'\0');
    for (;;)
    {
        const auto capacity = static_cast<DWORD>(buffer.size());
        const auto length = GetPrivateProfileStringW(section, wideKey.c_str(), fallback, buffer.data(),
                                                     capacity, path.c_str());
        if (length < capacity - 1)
        {
            buffer.resize(length);
            return buffer;
        }
        buffer.resize(2 * capacity);
    }
}

// Parse a numeric INI value, using the caller's fallback when it is absent or invalid.
float ReadNumber(const std::filesystem::path& path, const char* key, float fallback)
{
    const auto input = ReadValue(path, key);
    wchar_t* end{};
    const float value = std::wcstof(input.c_str(), &end);
    return end == input.c_str() || !std::isfinite(value) ? fallback : value;
}

// Visit the same descriptors used to construct the menu widgets.
template <class Visitor> void VisitSettings(const Visitor& visit)
{
    std::for_each(floatSettings.begin(), floatSettings.end(), visit);
    std::for_each(integerSettings.begin(), integerSettings.end(), visit);
    std::for_each(booleanSettings.begin(), booleanSettings.end(), visit);
    std::for_each(textureSettings.begin(), textureSettings.end(), visit);
}

// Overlay the keys present in one INI on the provided values.
void ReadIni(const std::filesystem::path& path, LiveSettings& settings)
{
    VisitSettings([&]<class T>(const LiveSetting<T>& setting)
    {
        auto& value = settings.*setting.member;
        if constexpr (std::is_same_v<T, TextureTerms>)
        {
            const auto fallback = ToWide(JoinTextureTerms(value));
            value = ParseTextureTerms(ToUtf8(ReadValue(path, setting.key, fallback.c_str())));
        }
        else
        {
            value = NormalizeSetting(setting, ReadNumber(path, setting.key, static_cast<float>(value)), value);
        }
    });
    for (const auto& setting : glassSettings)
    {
        auto& value = settings.glass.*setting.value;
        value = std::clamp(ReadNumber(path, setting.key, value), setting.minimum, setting.maximum);
    }
}

// Append a changed value using a float representation that round-trips without rounding drift.
template <class T> void AppendOverride(std::wstring& output, const char* key, const T& value, const T& base)
{
    if (value == base)
    {
        return;
    }
    output += WidenAscii(key);
    output += L'=';
    if constexpr (std::is_same_v<T, TextureTerms>)
    {
        output += L'"' + ToWide(JoinTextureTerms(value)) + L'"';
    }
    else
    {
        char number[64];
        const auto numeric = +value;
        const auto result = std::to_chars(number, number + sizeof(number), numeric);
        output += WidenAscii(std::string_view(number, result.ptr));
    }
    output += L"\r\n";
}

// Replace the overrides only after a complete new INI has been written and closed.
bool WriteIni(const std::filesystem::path& path, const LiveSettings& values, const LiveSettings& base)
{
    std::wstring contents = L"\uFEFF[Windowsill]\r\n";
    VisitSettings([&](const auto& setting)
    {
        AppendOverride(contents, setting.key, values.*setting.member, base.*setting.member);
    });
    for (const auto& setting : glassSettings)
    {
        AppendOverride(contents, setting.key, values.glass.*setting.value, base.glass.*setting.value);
    }

    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(contents.data()),
               static_cast<std::streamsize>(contents.size() * sizeof(wchar_t)));
    file.close();
    if (file && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        return true;
    }
    DeleteFileW(temporary.c_str());
    return false;
}
} // namespace

// Split filter text, trimming ASCII spaces and folding case as in the startup INI.
TextureTerms ParseTextureTerms(std::string_view input)
{
    TextureTerms terms;
    while (!input.empty())
    {
        const auto separator = input.find(',');
        auto term = input.substr(0, separator);
        const auto first = term.find_first_not_of(" \t");
        if (first != std::string_view::npos)
        {
            term = term.substr(first, term.find_last_not_of(" \t") - first + 1);
            auto& normalized = terms.emplace_back(term);
            std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        }
        if (separator == std::string_view::npos)
        {
            break;
        }
        input.remove_prefix(separator + 1);
    }
    return terms;
}

// Join normalized terms into the comma-separated INI format.
std::string JoinTextureTerms(const TextureTerms& terms)
{
    std::string result;
    for (const auto& term : terms)
    {
        if (!result.empty())
        {
            result += ',';
        }
        result += term;
    }
    return result;
}

// Refresh the outdoor snapshot when bounds, budget, or exterior discovery change.
bool CaptureInputsChanged(const LiveSettings& previous, const LiveSettings& updated)
{
    return previous.captureRadius != updated.captureRadius || previous.doorRadius != updated.doorRadius ||
           previous.maxDraws != updated.maxDraws || previous.maxRetainedMiB != updated.maxRetainedMiB ||
           previous.autoApertures != updated.autoApertures || previous.include != updated.include ||
           previous.exclude != updated.exclude;
}

// Refresh the interior pane list when its window selection options change.
bool DiscoveryInputsChanged(const LiveSettings& previous, const LiveSettings& updated)
{
    return previous.autoApertures != updated.autoApertures ||
           previous.legacyTextureMask != updated.legacyTextureMask || previous.include != updated.include ||
           previous.exclude != updated.exclude;
}

// Load the packaged defaults and user overrides before any runtime consumer starts.
void SettingsStore::Load(const std::filesystem::path& basePath)
{
    const auto path = std::filesystem::absolute(basePath);
    userPath = path.parent_path() / L"Windowsill.user.ini";
    base = {};
    ReadIni(path, base);
    auto loaded = base;
    ReadIni(userPath, loaded);
    auto initial = std::make_shared<const LiveSettings>(std::move(loaded));
    const std::scoped_lock lock(mutex);
    snapshot = {initial, initial};
}

// Share the current values, saved baseline, and active comparison in one read.
SettingsSnapshot SettingsStore::Read() const
{
    const std::scoped_lock lock(mutex);
    return snapshot;
}

// Publish only actual changes so consumers can reuse their current configuration.
void SettingsStore::Publish(LiveSettings edited, bool compareGlass)
{
    const std::scoped_lock lock(mutex);
    if (edited != *snapshot.current)
    {
        snapshot.current = std::make_shared<const LiveSettings>(std::move(edited));
        snapshot.saveStatus = SettingsSaveStatus::Ready;
    }
    snapshot.compareGlass = compareGlass;
}

// Restore only the selected page, preserving other pending edits and the glass comparison.
void SettingsStore::ResetPage(SettingsPage page)
{
    const auto before = Read();
    auto edited = *before.current;
    VisitSettings([&](const auto& setting)
    {
        if (setting.page == page)
        {
            edited.*setting.member = (*before.saved).*setting.member;
        }
    });
    Publish(std::move(edited), before.compareGlass);
}

// Save the edited snapshot and advance the comparison baseline after a successful write.
bool SettingsStore::Save()
{
    const auto before = Read();
    const bool saved = *before.current == *before.saved || WriteIni(userPath, *before.current, base);
    const std::scoped_lock lock(mutex);
    if (saved)
    {
        snapshot.saved = before.current;
    }
    snapshot.saveStatus = saved ? SettingsSaveStatus::Saved : SettingsSaveStatus::Failed;
    return saved;
}

// Keep the shared store alive until the game process exits.
SettingsStore& GameSettings()
{
    return ProcessLifetime<SettingsStore>();
}
} // namespace ws
