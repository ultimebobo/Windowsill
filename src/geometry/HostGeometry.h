// Find connected building shells and constrain cuts to the linked facade.
#pragma once
#include "core/PortalMath.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>
#include <utility>

namespace ws
{
// Bounds only limit removal of identified object-LOD proxies. They must never
// turn proximity or shared reference ownership into a reason to erase scenery.
inline bool ClipHostProxy(bool objectLODProxy, bool hasVolume)
{
    return objectLODProxy && hasVolume;
}
struct HostVolume
{
    Mat4 worldToBox{};
    bool valid{};
    // Test a world position against the oriented bounds.
    bool Contains(Vec3 world) const
    {
        if (!valid)
        {
            return false;
        }
        const auto p = Transform(worldToBox, world);
        return std::abs(p.x) < 1 && std::abs(p.y) < 1 && std::abs(p.z) < 1;
    }
    // Reference transforms contain rotation and uniform scale, so the normalized
    // box axes remain orthogonal. Convert each outside component to world units.
    float DistanceSquared(Vec3 world) const
    {
        if (!valid)
        {
            return std::numeric_limits<float>::infinity();
        }
        const auto p = Transform(worldToBox, world);
        const float components[]{p.x, p.y, p.z};
        float result = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const auto& row = worldToBox.m[axis];
            const float length2 = row[0] * row[0] + row[1] * row[1] + row[2] * row[2];
            if (!std::isfinite(components[axis]) || !std::isfinite(length2) || length2 <= 0)
            {
                return std::numeric_limits<float>::infinity();
            }
            const float outside = (std::max)(0.f, std::abs(components[axis]) - 1);
            result += outside * outside / length2;
        }
        return result;
    }
    // A doorway belongs near a facade, not the centre of an overlapping OBND.
    // Compare only vertical side planes: a low cellar door must not prefer a
    // neighboring building simply because it is close to that box's bottom.
    float SideDistanceSquared(Vec3 world) const
    {
        if (!valid)
        {
            return std::numeric_limits<float>::infinity();
        }
        const auto p = Transform(worldToBox, world);
        const float components[]{p.x, p.y};
        float result = std::numeric_limits<float>::infinity();
        for (unsigned axis = 0; axis < 2; ++axis)
        {
            const auto& row = worldToBox.m[axis];
            const float length2 = row[0] * row[0] + row[1] * row[1] + row[2] * row[2];
            if (std::isfinite(components[axis]) && std::isfinite(length2) && length2 > 0)
            {
                const float side = std::abs(1 - std::abs(components[axis]));
                result = (std::min)(result, side * side / length2);
            }
        }
        return result;
    }
};
// A large neighboring building can have a closer sphere center while its
// footprint is nowhere near the entrance. Prefer actual reference bounds;
// retain the old sphere fallback only when no valid nearby box is available.
template <class Shell> auto FindHost(std::span<const Shell> shells, Vec3 door)
{
    using Owner = decltype(Shell::owner);
    Owner owner{};
    bool bestVolume = false;
    float best = std::numeric_limits<float>::infinity(), bestSide = best, bestCenter = best;
    for (const auto& shell : shells)
    {
        const float center = Distance2(shell.center, door);
        const bool volume = shell.volume.valid;
        const float sphereDistance = (std::max)(0.f, std::sqrt(center) - shell.radius);
        const float distance = volume ? shell.volume.DistanceSquared(door) : sphereDistance * sphereDistance;
        const float side = volume ? shell.volume.SideDistanceSquared(door) : 0;
        if (!std::isfinite(distance) || distance > 128.f * 128.f)
        {
            continue;
        }
        if (!owner || (volume && !bestVolume) ||
            (volume == bestVolume &&
             (distance < best ||
              (distance == best &&
               (side < bestSide || (side == bestSide && (center < bestCenter ||
                                                         (center == bestCenter && shell.owner < owner))))))))
        {
            owner = shell.owner;
            bestVolume = volume;
            best = distance;
            bestSide = side;
            bestCenter = center;
        }
    }
    return owner;
}
// OBND is in reference-local coordinates. Preserve the reference's rotation
// and scale rather than expanding it into a world-axis box. A small margin
// accommodates integer-rounded record bounds and coincident LOD surfaces.
inline HostVolume MakeHostVolume(const Mat4& referenceToWorld, Vec3 low, Vec3 high, float margin = 8)
{
    HostVolume result;
    Mat4 inverse{};
    if (!std::isfinite(margin) || margin < 0 || !Inverse(referenceToWorld, inverse))
    {
        return result;
    }
    Mat4 normalize = Mat4::Identity();
    const float minimum[]{low.x, low.y, low.z}, maximum[]{high.x, high.y, high.z};
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        if (!std::isfinite(minimum[axis]) || !std::isfinite(maximum[axis]) || maximum[axis] <= minimum[axis])
        {
            return result;
        }
        const float half = (maximum[axis] - minimum[axis]) * .5f + margin;
        normalize.m[axis][axis] = 1 / half;
        normalize.m[axis][3] = -(minimum[axis] + maximum[axis]) * .5f / half;
    }
    result.worldToBox = normalize * inverse;
    result.valid = true;
    return result;
}
// Require substantial overlap on every separating box axis. Mere touching
// neighboring houses must not turn into a single building. Dragonsreach's
// entrance and main hall overlap by about 200 units on their connecting axis.
inline bool ConnectedHostVolumes(const HostVolume& a, const HostVolume& b, float overlap = 32)
{
    Mat4 inverseA{}, inverseB{};
    if (!a.valid || !b.valid || !Inverse(a.worldToBox, inverseA) || !Inverse(b.worldToBox, inverseB))
    {
        return false;
    }
    for (const auto pair : {std::pair{a.worldToBox, inverseB}, std::pair{b.worldToBox, inverseA}})
    {
        const auto relative = pair.first * pair.second;
        Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
        for (unsigned corner = 0; corner < 8; ++corner)
        {
            const auto p = Transform(
                relative, {corner & 1 ? 1.f : -1.f, corner & 2 ? 1.f : -1.f, corner & 4 ? 1.f : -1.f});
            low = {(std::min)(low.x, p.x), (std::min)(low.y, p.y), (std::min)(low.z, p.z)};
            high = {(std::max)(high.x, p.x), (std::max)(high.y, p.y), (std::max)(high.z, p.z)};
        }
        const float lows[]{low.x, low.y, low.z}, highs[]{high.x, high.y, high.z};
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const auto& row = pair.first.m[axis];
            const float units = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
            if ((std::min)(1.f, highs[axis]) - (std::max)(-1.f, lows[axis]) < overlap * units)
            {
                return false;
            }
        }
    }
    return true;
}
struct HostEntrance
{
    std::uint32_t host{}, cell{};
    bool independentSection{};
};

// Detect an unclaimed tall structure whose bounds overlap a building from below its base to above its roof.
inline bool StraddlesHostElevation(const HostVolume& host, const HostVolume& candidate)
{
    const auto& a = host.worldToBox.m[2];
    const auto& b = candidate.worldToBox.m[2];
    if (!host.valid || !candidate.valid || std::hypot(a[0], a[1]) > .001f * std::abs(a[2]) ||
        std::hypot(b[0], b[1]) > .001f * std::abs(b[2]) || a[2] <= 0 || b[2] <= 0)
    {
        return false;
    }
    const float hostHeight = 2 / a[2], candidateHeight = 2 / b[2];
    const float hostBase = (-1 - a[3]) / a[2], candidateBase = (-1 - b[3]) / b[2];
    const float allowance = .1f * hostHeight;
    return candidateHeight >= 1.8f * hostHeight && candidateBase < hostBase - allowance &&
           candidateBase + candidateHeight > hostBase + hostHeight + allowance;
}

// Traverse overlapping shells while respecting evidence of independent entrances.
template <class Shell>
std::vector<size_t> ConnectedHostShells(std::span<const Shell> shells, decltype(Shell::owner) owner,
                                        std::span<const HostEntrance> entrances = {}, std::uint32_t cell = 0)
{
    std::vector<size_t> result;
    for (size_t i = 0; i < shells.size(); ++i)
    {
        if (shells[i].owner == owner)
        {
            result.push_back(i);
            break;
        }
    }
    for (size_t next = 0; next < result.size() && result.size() < 16; ++next)
    {
        for (size_t i = 0; i < shells.size() && result.size() < 16; ++i)
        {
            bool sameInterior = false, otherInterior = false;
            for (const auto& entrance : entrances)
            {
                if (cell && entrance.host == shells[i].owner)
                {
                    sameInterior |= entrance.cell == cell && !entrance.independentSection;
                    otherInterior |= entrance.cell && (entrance.cell != cell || entrance.independentSection);
                }
            }
            // Overlapping record bounds are connectivity evidence, not shared
            // building identity. An independently entered interior is a graph
            // boundary, including for further shells reachable through it.
            if (!sameInterior && (otherInterior || StraddlesHostElevation(shells[result.front()].volume,
                                                                          shells[i].volume)))
            {
                continue;
            }
            if (std::find(result.begin(), result.end(), i) == result.end() &&
                ConnectedHostVolumes(shells[result[next]].volume, shells[i].volume))
            {
                result.push_back(i);
            }
        }
    }
    return result;
}
// Expand the first shell's oriented bounds to include a connected shell.
inline HostVolume MergeHostVolume(const HostVolume& a, const HostVolume& b)
{
    Mat4 boxToWorld{}, otherToWorld{};
    if (!a.valid || !b.valid || !Inverse(a.worldToBox, boxToWorld) || !Inverse(b.worldToBox, otherToWorld))
    {
        return a.valid ? a : b;
    }
    const auto relative = a.worldToBox * otherToWorld;
    Vec3 low{-1, -1, -1}, high{1, 1, 1};
    for (unsigned corner = 0; corner < 8; ++corner)
    {
        const auto p =
            Transform(relative, {corner & 1 ? 1.f : -1.f, corner & 2 ? 1.f : -1.f, corner & 4 ? 1.f : -1.f});
        low = {(std::min)(low.x, p.x), (std::min)(low.y, p.y), (std::min)(low.z, p.z)};
        high = {(std::max)(high.x, p.x), (std::max)(high.y, p.y), (std::max)(high.z, p.z)};
    }
    return MakeHostVolume(boxToWorld, low, high, 0);
}
} // namespace ws
