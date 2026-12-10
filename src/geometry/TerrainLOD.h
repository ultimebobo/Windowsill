// Retain the outdoor terrain LOD region and bounds used by the native vertex displacement.
#pragma once
#include "environment/Environment.h"
#include <cmath>

namespace ws
{
// Freeze the engine's absolute-world loaded-cell rectangle with its native interior border.
inline Float4 CaptureTerrainLODRange(Float4 loadedRange)
{
    if (!std::isfinite(loadedRange.x) || !std::isfinite(loadedRange.y) || !std::isfinite(loadedRange.z) ||
        !std::isfinite(loadedRange.w) || loadedRange.z <= 15 || loadedRange.w <= 15)
    {
        return {};
    }
    return {loadedRange.x, loadedRange.y, loadedRange.z - 15, loadedRange.w - 15};
}

// Enclose both the original skyline and the lowered portion of a partially covered terrain tile.
inline void ExpandTerrainLODBounds(const Mat4& world, Float4 range, Vec3& center, float& radius)
{
    if (range.z <= 0 || range.w <= 0)
    {
        return;
    }
    // The outdoor shader lowers local Z by 230 plus a tiny world-height correction.
    // Bound the correction over the whole sphere, including tiles crossing a grid edge.
    const float maximumDrop = 230.f + (std::abs(center.z) + radius) / 1e9f;
    const Vec3 halfDisplacement = TransformDirection(world, {0, 0, maximumDrop * .5f});
    center = center - halfDisplacement;
    radius += std::sqrt(Distance2(halfDisplacement, {}));
}
} // namespace ws
