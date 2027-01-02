// Schedule shared exterior passes without changing portal rays or glass draw order.
#pragma once
#include "rendering/WindowRenderBounds.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ws
{
struct WindowSceneryView
{
    Mat4 portal;
    std::array<float, 4> clipPlane;

    // Sharing requires the same parallax, depth, and facade clipping for every ray.
    bool operator==(const WindowSceneryView& other) const
    {
        for (unsigned row = 0; row < 4; ++row)
        {
            for (unsigned column = 0; column < 4; ++column)
            {
                if (portal.m[row][column] != other.portal.m[row][column])
                {
                    return false;
                }
            }
        }
        return clipPlane == other.clipPlane;
    }
};

struct WindowPassPane
{
    std::size_t index;
    WindowRenderRect bounds;
    float opacity;
};

struct WindowSceneryPass
{
    WindowSceneryView view;
    WindowRenderRect bounds;
    std::vector<WindowPassPane> panes;
    bool isolated;
};

// Determine whether two sets of exterior samples can touch the same pixels.
inline bool WindowRectsOverlap(WindowRenderRect first, WindowRenderRect second)
{
    return first.left < second.right && second.left < first.right &&
           first.top < second.bottom && second.top < first.bottom;
}

// Compare the cost of shared scissors without overflowing at large resolutions.
inline std::int64_t WindowRectArea(WindowRenderRect rect)
{
    return std::int64_t(rect.right - rect.left) * (rect.bottom - rect.top);
}

// Reuse a nearby pass when it saves submissions without shading a large gap between panes.
inline void AddWindowSceneryPass(std::vector<WindowSceneryPass>& passes, WindowSceneryView view,
                                 WindowPassPane pane, bool precipitation, bool isolated = false)
{
    if (!isolated)
    {
        // Bound planning work when every visible pane needs its own exterior view.
        constexpr std::size_t searchLimit = 16;
        const auto count = std::min(passes.size(), searchLimit);
        for (std::size_t offset = 0; offset < count; ++offset)
        {
            auto& pass = passes[passes.size() - 1 - offset];
            const bool overlaps = WindowRectsOverlap(pass.bounds, pane.bounds);
            if (!pass.isolated && (!precipitation || !overlaps) && pass.view == view)
            {
                const WindowRenderRect joined{std::min(pass.bounds.left, pane.bounds.left),
                                              std::min(pass.bounds.top, pane.bounds.top),
                                              std::max(pass.bounds.right, pane.bounds.right),
                                              std::max(pass.bounds.bottom, pane.bounds.bottom)};
                const auto passArea = WindowRectArea(pass.bounds);
                const auto paneArea = WindowRectArea(pane.bounds);
                if (WindowRectArea(joined) <= passArea + paneArea + std::min(passArea, paneArea) / 2)
                {
                    pass.bounds = joined;
                    pass.panes.push_back(pane);
                    return;
                }
            }
            // Moving ahead of an overlapping pass could change the order of blended glass.
            if (overlaps)
            {
                break;
            }
        }
    }
    passes.push_back({view, pane.bounds, {pane}, isolated});
}
} // namespace ws
