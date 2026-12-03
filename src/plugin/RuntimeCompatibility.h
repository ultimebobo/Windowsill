// Decide whether SKSE is loading Windowsill in a desktop Skyrim game runtime.
#pragma once
#include <SKSE/SKSE.h>

namespace ws
{
// Let SKSE and Address Library validate individual builds; admit only desktop SE/AE game families here.
inline bool CanLoadRuntime(const SKSE::LoadInterface& skse) noexcept
{
    const auto version = skse.RuntimeVersion();
    return !skse.IsEditor() && version.major() == 1 && version.minor() >= 5;
}
} // namespace ws
