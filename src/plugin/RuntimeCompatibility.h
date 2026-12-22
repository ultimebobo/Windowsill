// Decide whether SKSE is loading Windowsill in a supported Skyrim game runtime.
#pragma once
#include <SKSE/SKSE.h>

namespace ws
{
// Let Address Library validate desktop builds and admit the supported SKSEVR runtime.
inline bool CanLoadRuntime(const SKSE::LoadInterface& skse) noexcept
{
    const auto version = skse.RuntimeVersion();
    return !skse.IsEditor() &&
           (version == SKSE::RUNTIME_VR_1_4_15 || (version.major() == 1 && version.minor() >= 5));
}
} // namespace ws
