#pragma once
#include "config/Config.h"
#include "geometry/GeometryCapture.h"

namespace ws
{
struct ExteriorCapture
{
    std::shared_ptr<Snapshot> snapshot;
    SelectionStats selection;
    std::size_t candidates{};
};
ExteriorCapture CaptureExteriorSnapshot(RE::PlayerCharacter& player, RE::TES& tes, const Config& settings,
                                        WeatherTransition& transition);
void LogTextureDiagnostics(const Snapshot& snapshot);
} // namespace ws
