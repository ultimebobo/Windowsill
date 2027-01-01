// Bind exterior window placement to an entrance supported by the building shell.
#pragma once
#include "geometry/HostGeometry.h"
#include <numbers>
#include <numeric>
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

struct InteriorHeightRange
{
    float low{-INFINITY}, high{INFINITY};

    // Check whether an opening or a draw's bounds reach this part of the interior.
    bool Contains(float height, float radius = 0) const
    {
        return height + radius >= low && height - radius <= high;
    }
};

struct BuildingFacade
{
    Door anchor;
    HostVolume volume;
    std::vector<std::uint32_t> owners;
    InteriorHeightRange interiorHeight;
    HostVolume entranceVolume;
};

// Express a room-to-room threshold in the original exterior coordinate system.
// Only the exterior transition changes scale and applies the configured yaw correction.
inline BuildingFacade ContinueBuildingFacade(const BuildingFacade& parent, const Door& crossing,
                                             float scale, float correction = 0)
{
    const auto& anchor = parent.anchor;
    Mat4 toOutside{};
    if (!Inverse(ExteriorToInterior(anchor.inside, anchor.insideYaw, anchor.outside,
                                    anchor.outsideYaw, correction, scale), toOutside))
    {
        return {};
    }
    BuildingFacade child = parent;
    child.interiorHeight = {};
    child.anchor.cell = crossing.cell;
    child.anchor.interior = crossing.interior;
    child.anchor.inside = crossing.inside;
    child.anchor.insideYaw = crossing.insideYaw;
    child.anchor.outside = Transform(toOutside, crossing.outside);
    child.anchor.outsideYaw =
        crossing.outsideYaw - std::atan2(toOutside.m[1][0], toOutside.m[0][0]) - correction;
    return child;
}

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

// Opposing doors on the sides of a passage can have identical yaw on both ends.
// Use their signed separation to distinguish a half turn from a change of scale.
inline bool ReversesDoorPair(const Door& first, const Door& second, const HostVolume& volume)
{
    if (!volume.valid || first.host != second.host || first.cell != second.cell ||
        first.exterior == second.exterior || FacadeDoorAlignment(first, volume) > .25f ||
        FacadeDoorAlignment(second, volume) > .25f ||
        std::cos(first.insideYaw - second.insideYaw) > -.97f ||
        std::cos(first.outsideYaw - second.outsideYaw) > -.97f)
    {
        return false;
    }
    const auto alongDoor = [](Vec3 separation, float yaw)
    {
        const float span = std::hypot(separation.x, separation.y);
        if (span < 1 || std::abs(separation.z) > .2f * span)
        {
            return 0.f;
        }
        return (separation.x * std::sin(yaw) + separation.y * std::cos(yaw)) / span;
    };
    const float inside = alongDoor(second.inside - first.inside, first.insideYaw);
    const float outside = alongDoor(second.outside - first.outside, first.outsideYaw);
    return inside * outside > .97f;
}

// A doorway can link to a room built far above or below the rest of the same cell.
inline bool SharesInteriorHeight(const Door& anchor, const Door& door, const HostVolume& volume, float scale)
{
    if (!volume.valid)
    {
        return true;
    }
    const float inverseHalfHeight = std::abs(volume.worldToBox.m[2][2]);
    const float interiorRise = (door.inside.z - anchor.inside.z) / scale;
    const float exteriorRise = door.outside.z - anchor.outside.z;
    return std::abs(interiorRise - exteriorRise) * inverseHalfHeight <= 2;
}

// Use a nearby sibling door for unhosted entrances and a common pose for doors on the same shell group.
inline BuildingFacade BindBuildingFacade(const Door& transition, std::span<const FacadeShell> shells,
                                         std::span<const Door> buildingEntrances,
                                         std::span<const Door> transitionEntrances = {}, float scale = 1)
{
    BuildingFacade result{transition};
    std::vector<std::pair<const Door*, size_t>> siblings;
    std::vector<const Door*> doorsInWorld;
    for (const auto doors : {buildingEntrances, transitionEntrances})
    {
        for (const auto& door : doors)
        {
            if (!door.host || door.worldspace != transition.worldspace)
            {
                continue;
            }
            doorsInWorld.push_back(&door);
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

    const auto hasForeignEntrance = [&](std::uint32_t host)
    {
        return std::any_of(doorsInWorld.begin(), doorsInWorld.end(), [&](const Door* door)
                           { return door->host == host && door->cell && door->cell != transition.cell; });
    };
    const bool sharedHost = transition.host && hasForeignEntrance(transition.host);
    if (!transition.host || sharedHost)
    {
        // A recessed entry or vestibule can extend beyond the shell's normal host search.
        // Keep remote links to the same interior from claiming an unrelated exterior.
        constexpr float maximumVestibuleDepth = 512.f;
        auto nearest = std::tuple{maximumVestibuleDepth * maximumVestibuleDepth, 0.f, std::uint32_t{0}};
        for (const auto& [door, shell] : siblings)
        {
            const auto& volume = shells[shell].volume;
            const auto distance = volume.DistanceSquared(transition.outside);
            // An overlapping box with independent entrances can claim a recessed doorway.
            // Prefer its unambiguous sibling shell when both bounds contain the doorway.
            if (!SharesInteriorHeight(*door, transition, volume, scale) ||
                (sharedHost && (distance != 0 || hasForeignEntrance(door->host))))
            {
                continue;
            }
            const auto score = std::tuple{distance, Distance2(door->outside, transition.outside), door->exterior};
            if (score < nearest)
            {
                nearest = score;
                result.anchor = *door;
            }
        }
    }

    const auto anchorShell = std::find_if(shells.begin(), shells.end(),
                                          [&](const FacadeShell& shell) { return shell.owner == result.anchor.host; });
    if (anchorShell == shells.end())
    {
        return result;
    }
    const auto& anchorVolume = anchorShell->volume;
    const auto anchorHost = result.anchor.host;
    const auto belongsToAnchor = [&](const Door& door)
    {
        return door.host == anchorHost || !hasForeignEntrance(door.host) || !anchorVolume.Contains(door.outside);
    };
    std::vector<HostEntrance> evidence;
    for (const auto* door : doorsInWorld)
    {
        if (door->cell != transition.cell)
        {
            evidence.push_back({door->host, door->cell});
        }
        else if (!SharesInteriorHeight(result.anchor, *door, anchorVolume, scale))
        {
            evidence.push_back({door->host, door->cell, true});
            const auto boundary = std::midpoint(door->inside.z, result.anchor.inside.z);
            if (door->inside.z < result.anchor.inside.z)
            {
                result.interiorHeight.low = std::max(result.interiorHeight.low, boundary);
            }
            else
            {
                result.interiorHeight.high = std::min(result.interiorHeight.high, boundary);
            }
        }
        else if (belongsToAnchor(*door))
        {
            evidence.push_back({door->host, door->cell});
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
        if (std::find(connected.begin(), connected.end(), shell) != connected.end() &&
            result.interiorHeight.Contains(door->inside.z) && belongsToAnchor(*door))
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
    result.entranceVolume = shells[connected.front()].volume;
    for (const auto* door : doorsInWorld)
    {
        if (ReversesDoorPair(result.anchor, *door, result.entranceVolume))
        {
            result.anchor.outsideYaw += std::numbers::pi_v<float>;
            break;
        }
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
