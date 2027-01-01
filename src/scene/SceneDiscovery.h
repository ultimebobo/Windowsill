// Declare the discovery routines that supply captured scene geometry and door links.
#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"
#include "geometry/PaneCaptureCache.h"
#include "core/DeferredReleaseQueue.h"

namespace ws
{
struct PaneDiscovery
{
    std::vector<Draw> panes;
    std::vector<Door> crossings;
    unsigned windowTextures{}, unsupported{}, unprofiled{};
};
// Resolve the interior link of an exterior door.
std::optional<Door> DoorLink(RE::TESObjectREFR* exterior);
// Collect exterior building shells and their window geometry.
IncrementalTask DiscoverShells(Snapshot& snapshot,
                               const std::vector<RE::NiPointer<RE::TESObjectREFR>>& references,
                               const Config& settings, DeferredReleaseQueue& retirement,
                               RetainedTextureCache* textures = nullptr);
// Find a nearby link back to the captured exterior.
std::optional<Door> RecoverEntrance(const Snapshot& snapshot, RE::TESObjectCELL& cell,
                                    RE::PlayerCharacter& player, const Config& settings);
// Collect eligible interior panes without applying rendering limits.
IncrementalTask DiscoverPanes(PaneDiscovery& result, RE::TESObjectCELL& cell, const Config& settings,
                              bool changed, PaneCaptureCache& cache,
                              DeferredReleaseQueue& retirement,
                              RetainedTextureCache* textures = nullptr);
} // namespace ws
