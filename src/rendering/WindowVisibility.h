// Find panes that can contribute to the current eye and bound their exterior samples.
#pragma once
#include "rendering/ProjectionPolicy.h"
#include "rendering/WindowRenderBounds.h"
#include <optional>

namespace ws
{
class WindowVisibility
{
  public:
    // Keep the eye's jitter and use conventional depth to clip projected bounds at the near plane.
    WindowVisibility(const Mat4& projection, Vec3 origin, unsigned width, unsigned height, float padding,
                     bool reversedDepth = false)
        : view(reversedDepth ? ConventionalViewDepth(projection) : projection), frustum(view), origin(origin),
          width(width), height(height), padding(padding)
    {
    }

    // Reject only panes that cannot contribute a pixel to this eye.
    std::optional<WindowRenderRect> Bounds(Vec3 center, float radius, Vec3 normal, WindowPaneSize size) const
    {
        const auto relative = center - origin;
        if (!frustum.Visible(relative, radius + .01f))
        {
            return std::nullopt;
        }
        const auto bounds = ProjectWindowBounds(view, relative, normal, size, width, height, padding);
        if (bounds.left >= bounds.right || bounds.top >= bounds.bottom)
        {
            return std::nullopt;
        }
        return bounds;
    }

  private:
    Mat4 view;
    SphereFrustum frustum;
    Vec3 origin;
    unsigned width, height;
    float padding;
};
} // namespace ws
