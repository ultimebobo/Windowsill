// Declare the discovery routines that supply captured scene geometry and door links.
#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"

namespace ws
{
struct PaneDiscovery
{
    std::vector<Draw> panes;
    unsigned windowTextures{}, unsupported{}, unprofiled{};
};
// Resolve the interior link of an exterior door.
std::optional<Door> DoorLink(RE::TESObjectREFR* exterior);
// Collect exterior building shells and their window geometry.
void DiscoverShells(Snapshot& snapshot, RE::PlayerCharacter& player, RE::TES& tes, const Config& settings);
// Find a nearby link back to the captured exterior.
std::optional<Door> RecoverEntrance(const Snapshot& snapshot, RE::TESObjectCELL& cell,
                                    RE::PlayerCharacter& player, const Config& settings);
// Collect eligible interior panes without applying rendering limits.
PaneDiscovery DiscoverPanes(RE::TESObjectCELL& cell, const Config& settings, bool changed);
} // namespace ws
