// Index retained static scenery so each window can find its own draw candidates.
#pragma once
#include "core/PortalMath.h"
#include <algorithm>
#include <limits>
#include <span>
#include <vector>

namespace ws
{
class SceneryVisibility
{
  public:
    // Build a spatial hierarchy once for the captured geometry. Moving bounds are evaluated per view.
    template <class Draw>
    void Build(std::span<const Draw> draws)
    {
        entries.clear();
        nodes.clear();
        moving.clear();
        entries.reserve(draws.size());
        for (std::size_t index = 0; index < draws.size(); ++index)
        {
            const auto& draw = draws[index];
            const auto extent = std::sqrt(Distance2(draw.center, {})) + draw.radius;
            if (draw.motion || draw.radius < 0 || !std::isfinite(extent))
            {
                moving.push_back(index);
            }
            else
            {
                entries.push_back({draw.center, draw.radius, index});
            }
        }
        if (!entries.empty())
        {
            BuildNode(0, entries.size());
        }
    }

    // Return candidates in capture order so material and depth submission keep their existing ordering.
    void Query(const SphereFrustum& frustum, std::vector<std::size_t>& candidates) const
    {
        candidates.assign(moving.begin(), moving.end());
        if (!nodes.empty())
        {
            Collect(0, frustum, candidates);
        }
        std::ranges::sort(candidates);
    }

  private:
    struct Entry
    {
        Vec3 center;
        float radius;
        std::size_t index;
    };

    struct Node
    {
        Vec3 center;
        float radius;
        std::size_t first, end, right;
    };

    // Split the enclosing bounds along their widest axis until a leaf is cheap to scan.
    void BuildNode(std::size_t first, std::size_t end)
    {
        const auto infinity = std::numeric_limits<float>::infinity();
        std::array<float, 3> low{infinity, infinity, infinity};
        std::array<float, 3> high{-infinity, -infinity, -infinity};
        for (std::size_t index = first; index < end; ++index)
        {
            const auto& entry = entries[index];
            const float coordinates[]{entry.center.x, entry.center.y, entry.center.z};
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                low[axis] = std::min(low[axis], coordinates[axis] - entry.radius);
                high[axis] = std::max(high[axis], coordinates[axis] + entry.radius);
            }
        }
        const std::array size{high[0] - low[0], high[1] - low[1], high[2] - low[2]};
        const Vec3 center{low[0] + size[0] * .5f, low[1] + size[1] * .5f, low[2] + size[2] * .5f};
        // Keep the sphere conservative when a small mesh lies at large world coordinates.
        const float padding = .01f + std::max({std::abs(center.x), std::abs(center.y), std::abs(center.z)}) *
                                        (4 * std::numeric_limits<float>::epsilon());
        const auto node = nodes.size();
        nodes.push_back({center, std::hypot(size[0], size[1], size[2]) * .5f + padding, first, end, 0});
        constexpr std::size_t leafSize = 16;
        if (end - first <= leafSize)
        {
            return;
        }
        constexpr std::array coordinates{&Vec3::x, &Vec3::y, &Vec3::z};
        const auto axis = std::ranges::max_element(size) - size.begin();
        const auto coordinate = coordinates[axis];
        const auto middle = first + (end - first) / 2;
        std::ranges::nth_element(entries.begin() + first, entries.begin() + middle, entries.begin() + end,
                                 {}, [coordinate](const Entry& entry) { return entry.center.*coordinate; });
        BuildNode(first, middle);
        nodes[node].right = nodes.size();
        BuildNode(middle, end);
    }

    // Reject whole branches and test the original spheres at the leaves.
    void Collect(std::size_t index, const SphereFrustum& frustum, std::vector<std::size_t>& candidates) const
    {
        const auto& node = nodes[index];
        if (!frustum.Visible(node.center, node.radius))
        {
            return;
        }
        if (node.right)
        {
            Collect(index + 1, frustum, candidates);
            Collect(node.right, frustum, candidates);
            return;
        }
        for (std::size_t entryIndex = node.first; entryIndex < node.end; ++entryIndex)
        {
            const auto& entry = entries[entryIndex];
            if (frustum.Visible(entry.center, entry.radius))
            {
                candidates.push_back(entry.index);
            }
        }
    }

    std::vector<Entry> entries;
    std::vector<Node> nodes;
    std::vector<std::size_t> moving;
};
} // namespace ws
