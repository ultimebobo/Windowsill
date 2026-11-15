// Describe how a setting is labeled and explained in the in-game menu.
#pragma once

namespace ws
{
struct SettingPresentation
{
    const char* tooltip;
    const char* format{};
    const char* hint{};
};
} // namespace ws
