// Estimate exterior sight lines for texture budgeting without culling geometry or shadow casters.
#pragma once
#include "scene/BuildingFacade.h"
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace ws
{
class WindowMaterialPriority
{
  public:
    enum class Rank { Direct, Peripheral, Behind, Distant };

    // The destination is unknown outdoors. Prefer the entrance closest to the capture origin.
    void ConsiderEntrance(const Door& door, Vec3 origin)
    {
        const auto distance = Distance2(door.outside, origin);
        if (distance < nearest)
        {
            nearest = distance;
            host = door.host;
        }
    }

    // Use the entrance's oriented shell, including its world rotation and scale.
    void ConsiderShell(const FacadeShell& shell)
    {
        if (!host || shell.owner != host || !shell.volume.valid)
        {
            return;
        }
        volume = shell.volume;
        for (unsigned axis = 0; axis < 2; ++axis)
        {
            const auto& row = volume.worldToBox.m[axis];
            const float length = std::hypot(row[0], row[1], row[2]);
            if (!std::isfinite(length) || length <= 0)
            {
                volume.valid = false;
                return;
            }
            extent[axis] = 1 / length;
        }
    }

    // Merge openings by outward direction so ranking each draw costs at most four side tests.
    void IncludeWindow(std::uint32_t owner, Vec3 center, float radius)
    {
        if (!host || owner != host || !std::isfinite(radius) || radius < 0)
        {
            return;
        }
        openings.push_back(center);
        if (!volume.valid)
        {
            return;
        }
        const auto local = Transform(volume.worldToBox, center);
        const float coordinates[]{local.x, local.y};
        const float gapX = std::abs(std::abs(local.x) - 1) * extent[0];
        const float gapY = std::abs(std::abs(local.y) - 1) * extent[1];
        if (!std::isfinite(gapX) || !std::isfinite(gapY))
        {
            return;
        }
        const unsigned axis = gapX <= gapY ? 0 : 1;
        const float depth = std::abs(coordinates[axis]) * extent[axis];
        // A combined mesh spanning the shell centre gives no reliable outward direction.
        if (depth <= radius || std::min(gapX, gapY) >= depth)
        {
            return;
        }
        auto& side = sides[axis * 2 + (coordinates[axis] < 0)];
        const float along = coordinates[1 - axis] * extent[1 - axis];
        side.start = std::min(side.start, depth - radius);
        side.low = std::min(side.low, along - radius);
        side.high = std::max(side.high, along + radius);
        active = true;
    }

    // The host can surround the camera even if combined glazing has no reliable facing.
    bool IsHost(std::uint32_t owner) const
    {
        return host && owner == host;
    }

    // Include separately owned rails and masonry within roughly one person's height of the glass.
    bool NearOpening(Vec3 center, float radius) const
    {
        if (!std::isfinite(radius) || radius < 0)
        {
            return false;
        }
        const float reach = radius + 128.f;
        for (const auto opening : openings)
        {
            if (Distance2(center, opening) <= reach * reach)
            {
                return true;
            }
        }
        return false;
    }

    // Prefer head-on views, then oblique views. No vertical cut excludes upper floors or terrain.
    Rank Classify(Vec3 center, float radius, bool distant) const
    {
        if (distant)
        {
            return Rank::Distant;
        }
        if (!active || !std::isfinite(radius) || radius < 0)
        {
            return Rank::Peripheral;
        }
        const auto local = Transform(volume.worldToBox, center);
        const float position[]{local.x * extent[0], local.y * extent[1]};
        Rank rank = Rank::Behind;
        for (unsigned index = 0; index < sides.size(); ++index)
        {
            const auto& side = sides[index];
            const auto axis = index / 2;
            const float outward = index % 2 ? -position[axis] : position[axis];
            const float reach = outward - side.start + radius;
            if (reach < 0)
            {
                continue;
            }
            const auto lateral = position[1 - axis];
            // A 45-degree half-angle is a priority boundary only. Wider rays remain eligible.
            if (lateral + radius >= side.low - reach && lateral - radius <= side.high + reach)
            {
                return Rank::Direct;
            }
            rank = Rank::Peripheral;
        }
        return rank;
    }

  private:
    static constexpr float infinity = std::numeric_limits<float>::infinity();
    struct Side
    {
        float start{infinity}, low{infinity}, high{-infinity};
    };
    std::array<Side, 4> sides{};
    HostVolume volume{};
    std::vector<Vec3> openings;
    std::array<float, 2> extent{};
    std::uint32_t host{};
    float nearest{infinity};
    bool active{};
};
} // namespace ws
