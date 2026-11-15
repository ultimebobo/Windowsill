// Define Windowsill's startup configuration and aperture profiles.
#pragma once
#include "core/PCH.h"
#include "config/Aperture.h"
#include "config/LiveSettings.h"

namespace ws
{
struct Config : LiveSettings
{
    bool enabled{true};
    std::filesystem::path mappingLogDirectory;
    std::vector<ApertureProfile> apertures;
    // Read the startup INI and optional aperture profiles.
    void Load();
};
extern Config config;

} // namespace ws
