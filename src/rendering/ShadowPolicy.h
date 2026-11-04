#pragma once
#include "core/PortalMath.h"
#include <algorithm>
#include <cstddef>

namespace ws
{
inline constexpr unsigned shadowResolution = 4096;
// Preserve fine solar movement; presentation interpolates completed maps.
inline bool ShadowLightChanged(Vec3 cached, Vec3 current)
{
    return Distance2(cached, current) > 0.000001f;
}
inline float ShadowBlend(float elapsed, float duration)
{
    return std::clamp(elapsed / std::max(0.1f, duration), 0.f, 1.f);
}
inline float ShadowBlendDuration(float interval)
{
    // Menus, looking away and loading screens are not a shadow update cadence.
    return std::clamp(interval, 0.1f, 2.f);
}
struct ShadowCursor
{
    std::size_t draw{}, range{};
};
// Bound actual GPU submissions, including meshes containing many index ranges.
// A separate destination map keeps partial batches out of the visible image.
template <class Geometry, class Prepare, class Submit, class Expired>
bool RenderShadowBatch(const Geometry& geometry, ShadowCursor& cursor, Prepare prepare, Submit submit,
                       Expired expired)
{
    unsigned draws = 0, visited = 0;
    while (cursor.draw < geometry.size() && draws < 128 && visited < 256 && !expired())
    {
        const auto& draw = geometry[cursor.draw];
        ++visited;
        if (!prepare(draw))
        {
            ++cursor.draw;
            cursor.range = 0;
            continue;
        }
        while (cursor.range < draw.ranges.size() && draws < 128 && !expired())
        {
            submit(draw.ranges[cursor.range++]);
            ++draws;
        }
        if (cursor.range == draw.ranges.size())
        {
            ++cursor.draw;
            cursor.range = 0;
        }
    }
    return cursor.draw == geometry.size();
}
} // namespace ws
