// Select in-view window surfaces, with an optional explicit rendering budget.
#pragma once
#include "core/PortalMath.h"
#include <algorithm>
#include <span>
#include <vector>

namespace ws
{
// Select eligible surfaces from the union of the active views before applying the pane limit.
template <class Window>
std::vector<const Window*> SelectVisibleWindows(std::span<const Window> windows, const Mat4& view,
                                               Vec3 playerPosition, float paneRange, unsigned maxPanes,
                                               const Mat4* secondView = nullptr)
{
    const SphereFrustum frustum(view);
    const SphereFrustum secondFrustum(secondView ? *secondView : view);
    const float rangeSquared = paneRange * paneRange;
    std::vector<const Window*> visible;
    for (const auto& window : windows)
    {
        if (Distance2(window.pane.center, playerPosition) <= rangeSquared &&
            (frustum.Visible(window.pane.center, window.pane.radius) ||
             (secondView && secondFrustum.Visible(window.pane.center, window.pane.radius))))
        {
            visible.push_back(&window);
        }
    }
    if (maxPanes && visible.size() > maxPanes)
    {
        std::stable_sort(visible.begin(), visible.end(),
                         [&](const Window* first, const Window* second)
                         {
                             return Distance2(first->pane.center, playerPosition) <
                                    Distance2(second->pane.center, playerPosition);
                         });
        visible.resize(maxPanes);
    }
    return visible;
}
} // namespace ws
