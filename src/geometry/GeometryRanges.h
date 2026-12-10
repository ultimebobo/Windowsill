// Freeze the source renderer's visible triangle ranges, including whole-mesh visibility caches.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ws
{
struct IndexRange
{
    unsigned first{}, count{};
};
// Freeze the visible ranges, not just the backing buffer. Hidden object-LOD
// sections share that buffer with distant scenery and can cover detailed meshes.
// Use a clean renderer cache exactly as drawn, including whole-mesh fast paths.
// Only dirty caches require reconstruction from authored segment visibility.
template <class Segment>
std::optional<std::vector<IndexRange>> VisibleSegments(std::span<const Segment> segments, unsigned indexCount,
                                                       bool nonSegmented, bool dirty = true)
{
    std::vector<IndexRange> ranges;
    if (dirty && nonSegmented)
    {
        if (!segments.empty() && segments.front().unkFlags && indexCount)
        {
            ranges.push_back({0, indexCount});
        }
        return ranges;
    }
    for (const auto& segment : segments)
    {
        const auto visible = dirty ? segment.unkFlags : segment.flags;
        const auto triangles = dirty ? segment.unkTriCount : segment.numTris;
        if (!visible || !triangles)
        {
            continue;
        }
        const auto count = static_cast<std::uint64_t>(triangles) * 3;
        if (segment.index > indexCount || count > indexCount - segment.index)
        {
            return std::nullopt;
        }
        if (!ranges.empty())
        {
            auto& previous = ranges.back();
            if (segment.index < previous.first + previous.count)
            {
                return std::nullopt;
            }
            if (segment.index == previous.first + previous.count)
            {
                previous.count += static_cast<unsigned>(count);
                continue;
            }
        }
        ranges.push_back({segment.index, static_cast<unsigned>(count)});
    }
    return ranges;
}
// Freeze the mesh's selected authored LOD levels without including hidden index ranges.
inline std::optional<IndexRange> MeshLODRange(std::span<const std::uint32_t, 3> triangles, unsigned mode,
                                              unsigned indexCount)
{
    const unsigned level = mode & 0x7f;
    const bool single = (mode & 0x80) != 0;
    if (level > 3 || (single && level == 3))
    {
        return std::nullopt;
    }
    std::uint64_t first = 0, count = 0;
    for (unsigned i = 0; i < 3; ++i)
    {
        if (single && i < level)
        {
            first += static_cast<std::uint64_t>(triangles[i]) * 3;
        }
        if (single ? i == level : i < level)
        {
            count += static_cast<std::uint64_t>(triangles[i]) * 3;
        }
    }
    if (first > indexCount || count > indexCount - first)
    {
        return std::nullopt;
    }
    return IndexRange{static_cast<unsigned>(first), static_cast<unsigned>(count)};
}
} // namespace ws
