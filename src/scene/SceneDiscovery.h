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
std::optional<Door> DoorLink(RE::TESObjectREFR* exterior);
void DiscoverShells(Snapshot& snapshot, RE::PlayerCharacter& player, RE::TES& tes, const Config& settings);
std::optional<Door> RecoverEntrance(const Snapshot& snapshot, RE::TESObjectCELL& cell,
                                    RE::PlayerCharacter& player, const Config& settings);
PaneDiscovery DiscoverPanes(RE::TESObjectCELL& cell, RE::PlayerCharacter& player, const Config& settings,
                            bool changed);
} // namespace ws
