// Bind exterior window placement to an entrance supported by the building shell.
#pragma once
#include "geometry/HostGeometry.h"
#include <tuple>

namespace ws
{
struct Door
{
    std::uint32_t exterior{}, interior{}, cell{}, worldspace{}, host{};
    Vec3 outside{}, inside{};
    float outsideYaw{}, insideYaw{};
};

struct FacadeShell
{
    std::uint32_t owner;
    Vec3 center;
    float radius;
    HostVolume volume;
};

struct BuildingFacade
{
    Door anchor;
    HostVolume volume;
    std::vector<std::uint32_t> owners;
};

// Measure how closely the door faces across the nearest vertical side of its shell.
inline float FacadeDoorAlignment(const Door& door, const HostVolume& volume)
{
    if (!volume.valid)
    {
        return 0;
    }
    const auto point = Transform(volume.worldToBox, door.outside);
    const float coordinates[]{point.x, point.y};
    const float forwardX = std::sin(door.outsideYaw), forwardY = std::cos(door.outsideYaw);
    float closest = std::numeric_limits<float>::infinity(), alignment = 0;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const auto& side = volume.worldToBox.m[axis];
        const float rate = std::hypot(side[0], side[1]);
        if (!std::isfinite(rate) || rate <= 0)
        {
            continue;
        }
        const float distance = std::abs(1 - std::abs(coordinates[axis])) / rate;
        const float facing = std::abs(side[0] * forwardX + side[1] * forwardY) / rate;
        if (distance < closest || (distance == closest && facing > alignment))
        {
            closest = distance;
            alignment = facing;
        }
    }
    return alignment;
}

// Use a nearby sibling door for unhosted entrances and a common pose for doors on the same shell group.
inline BuildingFacade BindBuildingFacade(const Door& transition, std::span<const FacadeShell> shells,
                                         std::span<const Door> buildingEntrances,
                                         std::span<const Door> transitionEntrances = {})
{
    BuildingFacade result{transition};
    std::vector<HostEntrance> evidence;
    std::vector<std::pair<const Door*, size_t>> siblings;
    for (const auto doors : {buildingEntrances, transitionEntrances})
    {
        for (const auto& door : doors)
        {
            if (!door.host || door.worldspace != transition.worldspace)
            {
                continue;
            }
            evidence.push_back({door.host, door.cell});
            if (door.cell == transition.cell && door.exterior != transition.exterior)
            {
                const auto shell = std::find_if(shells.begin(), shells.end(),
                                                [&](const auto& item) { return item.owner == door.host; });
                if (shell != shells.end())
                {
                    siblings.emplace_back(&door, static_cast<size_t>(shell - shells.begin()));
                }
            }
        }
    }

    if (!transition.host)
    {
        // A recessed entry or vestibule can extend beyond the shell's normal host search.
        // Keep remote links to the same interior from claiming an unrelated exterior.
        constexpr float maximumVestibuleDepth = 512.f;
        auto nearest = std::tuple{maximumVestibuleDepth * maximumVestibuleDepth, 0.f, std::uint32_t{0}};
        for (const auto& [door, shell] : siblings)
        {
            const auto distance = shells[shell].volume.DistanceSquared(transition.outside);
            const auto score = std::tuple{distance, Distance2(door->outside, transition.outside), door->exterior};
            if (score < nearest)
            {
                nearest = score;
                result.anchor = *door;
            }
        }
    }

    evidence.push_back({result.anchor.host, result.anchor.cell});
    auto connected = ConnectedHostShells(shells, result.anchor.host, evidence, transition.cell);
    if (connected.empty())
    {
        return result;
    }
    // The placement solver uses the anchor yaw to compare window facades. Prefer the
    // door most square to its shell's side, with geometric tie-breaks for parallel doors.
    const auto score = [](const Door& door, const HostVolume& volume)
    {
        return std::tuple{-FacadeDoorAlignment(door, volume), volume.SideDistanceSquared(door.outside),
                          door.outside.x, door.outside.y, door.outside.z, door.exterior};
    };
    auto best = score(result.anchor, shells[connected.front()].volume);
    for (const auto& [door, shell] : siblings)
    {
        if (std::find(connected.begin(), connected.end(), shell) != connected.end())
        {
            const auto candidate = score(*door, shells[shell].volume);
            if (candidate < best)
            {
                best = candidate;
                result.anchor = *door;
            }
        }
    }
    if (shells[connected.front()].owner != result.anchor.host)
    {
        connected = ConnectedHostShells(shells, result.anchor.host, evidence, transition.cell);
    }
    // Preserve the anchor's box axes and merge the other bounds in a stable order.
    std::sort(connected.begin() + 1, connected.end(),
              [&](size_t first, size_t second) { return shells[first].owner < shells[second].owner; });
    for (const auto index : connected)
    {
        const auto& shell = shells[index];
        result.owners.push_back(shell.owner);
        result.volume = MergeHostVolume(result.volume, shell.volume);
    }
    return result;
}
} // namespace ws
