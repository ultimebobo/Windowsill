// Project retained glass bounds into the eye's render target.
#pragma once
#include "core/PortalMath.h"
#include <algorithm>
#include <limits>

namespace ws
{
struct WindowPaneSize
{
    float width, height, halfDepth;
};

struct WindowRenderRect
{
    long left, top, right, bottom;
};

// Bound the glass and its distortion samples, including panes that cross the near plane.
inline WindowRenderRect ProjectWindowBounds(const Mat4& view, Vec3 center, Vec3 normal, WindowPaneSize pane,
                                           unsigned width, unsigned height, float padding)
{
    const WindowRenderRect full{0, 0, static_cast<long>(width), static_cast<long>(height)};
    if (!(pane.width > 0 && pane.height > 0))
    {
        return full;
    }

    std::array<std::array<float, 4>, 8> corners;
    const float halfWidth = pane.width * .5f;
    const float halfHeight = pane.height * .5f;
    // Cover roundoff when the measured face is flat or the scene uses large world coordinates.
    const float halfDepth = pane.halfDepth + .01f;
    for (unsigned index = 0; index < corners.size(); ++index)
    {
        const float side = index & 1 ? halfWidth : -halfWidth;
        const float up = index & 2 ? halfHeight : -halfHeight;
        const float depth = index & 4 ? halfDepth : -halfDepth;
        const Vec3 point{center.x - normal.y * side + normal.x * depth,
                         center.y + normal.x * side + normal.y * depth, center.z + up};
        for (unsigned axis = 0; axis < 4; ++axis)
        {
            const auto& row = view.m[axis];
            corners[index][axis] = row[0] * point.x + row[1] * point.y + row[2] * point.z + row[3];
            if (!std::isfinite(corners[index][axis]))
            {
                return full;
            }
        }
    }

    float left = std::numeric_limits<float>::infinity(), top = left;
    float right = -left, bottom = -top;
    // Add each vertex of the clipped box to the screen-space bounds.
    const auto include = [&](float x, float y, float w)
    {
        if (w <= 0)
        {
            return false;
        }
        x = (x / w * .5f + .5f) * width;
        y = (.5f - y / w * .5f) * height;
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x);
        bottom = std::max(bottom, y);
        return true;
    };
    for (unsigned index = 0; index < corners.size(); ++index)
    {
        const auto& corner = corners[index];
        if (corner[2] < 0)
        {
            continue;
        }
        if (!include(corner[0], corner[1], corner[3]))
        {
            return full;
        }
        for (unsigned edge : {1u, 2u, 4u})
        {
            const auto& other = corners[index ^ edge];
            if (other[2] < 0)
            {
                const float weight = corner[2] / (corner[2] - other[2]);
                if (!include(std::lerp(corner[0], other[0], weight),
                             std::lerp(corner[1], other[1], weight),
                             std::lerp(corner[3], other[3], weight)))
                {
                    return full;
                }
            }
        }
    }
    if (left > right)
    {
        return {};
    }
    return {static_cast<long>(std::clamp(std::floor(left) - padding, 0.f, float(width))),
            static_cast<long>(std::clamp(std::floor(top) - padding, 0.f, float(height))),
            static_cast<long>(std::clamp(std::ceil(right) + padding, 0.f, float(width))),
            static_cast<long>(std::clamp(std::ceil(bottom) + padding, 0.f, float(height)))};
}
} // namespace ws
