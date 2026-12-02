// Define Windowsill's startup configuration and aperture profiles.
#pragma once
#include "core/PCH.h"
#include "config/ApertureProfiles.h"
#include "config/LiveSettings.h"

namespace ws
{
struct Config : LiveSettings
{
    bool performanceProfiling{};
    std::filesystem::path mappingLogDirectory;
    ApertureProfiles apertures;
    // Read the startup INI and optional aperture profiles.
    void Load();
};
extern Config config;

} // namespace ws
