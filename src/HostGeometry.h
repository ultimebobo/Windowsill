#pragma once
#include "PortalMath.h"
#include <algorithm>
#include <limits>
#include <span>

namespace ws
{
// Bounds only limit removal of identified object-LOD proxies. They must never
// turn proximity or shared reference ownership into a reason to erase scenery.
inline bool ClipHostProxy(bool objectLODProxy, bool hasVolume)
{
    return objectLODProxy && hasVolume;
}
// A reveal cuts only opaque detail owned by the linked shell. Unknown owners,
// separate doors/railings, terrain, and transparent foliage are never candidates.
inline bool ClipHostReveal(bool hostOwned, bool proxy, bool landscape, bool transparent, bool hasVolume,
                           float depth)
{
    return hostOwned && !proxy && !landscape && !transparent && hasVolume && std::isfinite(depth) &&
           depth > 0;
}
struct HostVolume
{
    Mat4 worldToBox{};
    bool valid{};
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
};
// A large neighboring building can have a closer sphere center while its
// footprint is nowhere near the entrance. Prefer actual reference bounds;
// retain the old sphere fallback only when no valid nearby box is available.
template <class Shell> auto FindHost(std::span<const Shell> shells, Vec3 door)
{
    using Owner = decltype(Shell::owner);
    Owner owner{};
    bool bestVolume = false;
    float best = std::numeric_limits<float>::infinity(), bestCenter = best;
    for (const auto& shell : shells)
    {
        const float center = Distance2(shell.center, door);
        const bool volume = shell.volume.valid;
        const float sphereDistance = (std::max)(0.f, std::sqrt(center) - shell.radius);
        const float distance = volume ? shell.volume.DistanceSquared(door) : sphereDistance * sphereDistance;
        if (!std::isfinite(distance) || distance > 128.f * 128.f)
        {
            continue;
        }
        if (!owner || (volume && !bestVolume) ||
            (volume == bestVolume &&
             (distance < best ||
              (distance == best && (center < bestCenter || (center == bestCenter && shell.owner < owner))))))
        {
            owner = shell.owner;
            bestVolume = volume;
            best = distance;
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
} // namespace ws
