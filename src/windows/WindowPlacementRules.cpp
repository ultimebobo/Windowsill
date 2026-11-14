// Run window correspondence and facade fitting for captured scene geometry.
#include "windows/WindowPlacementRules.h"
#include <map>

namespace ws
{
namespace
{
// Check whether a larger, nearly coplanar surface covers a pane from another mesh.
bool CoversWindowPane(const WindowSurface& overlay, const WindowSurface& pane)
{
    const auto offset = overlay.center - pane.center;
    const Vec3 tangent{-pane.normal.y, pane.normal.x, 0};
    const float depth = std::abs(WindowDot(offset, pane.normal));
    return std::abs(WindowDot(overlay.normal, pane.normal)) >= .999f &&
           depth <= .08f * std::min(pane.width, pane.height) &&
           overlay.width * overlay.height >= 1.15f * pane.width * pane.height &&
           std::abs(WindowDot(offset, tangent)) + .45f * pane.width <= .5f * overlay.width &&
           std::abs(offset.z) + .45f * pane.height <= .5f * overlay.height;
}

// Exclude overlapping panels when the backing pane belongs to a better-supported window reference.
std::vector<std::uint8_t> InteriorWindowOverlays(std::span<const WindowSurface> panes,
                                                 std::span<const MappingSource> sources)
{
    if (panes.size() != sources.size())
    {
        return {};
    }
    std::map<std::uint32_t, size_t> counts;
    std::vector<size_t> valid;
    for (size_t index = 0; index < panes.size(); ++index)
    {
        if (sources[index].owner && ValidWindowSurface(panes[index]))
        {
            valid.push_back(index);
            ++counts[sources[index].owner];
        }
    }
    if (counts.size() < 2)
    {
        return {};
    }
    std::vector<std::uint8_t> ignored(panes.size());
    for (const auto overlay : valid)
    {
        const auto owner = sources[overlay].owner;
        const auto support = counts.at(owner);
        ignored[overlay] = std::any_of(valid.begin(), valid.end(),
                                       [&](size_t pane)
                                       {
                                           return sources[pane].owner != owner &&
                                                  counts.at(sources[pane].owner) > support &&
                                                  CoversWindowPane(panes[overlay], panes[pane]);
                                       });
    }
    return ignored;
}
} // namespace

// Run the same complete placement pipeline for live geometry and numeric replays.
std::vector<WindowPlacement> PlaceWindows(const WindowPlacementInput& input, WindowMatchReport& report,
                                          FacadeMeshes walls, FacadeMeshes preferredWalls)
{
    std::vector<std::uint32_t> exteriorOwners;
    if (input.outsideSources.size() == input.outside.size())
    {
        exteriorOwners.reserve(input.outsideSources.size());
        for (const auto& source : input.outsideSources)
        {
            exteriorOwners.push_back(source.owner);
        }
    }
    const auto overlays = InteriorWindowOverlays(input.inside, input.insideSources);
    auto placements = AlignWindows(input.inside, input.outside, input.doorPortal, input.hostVolume,
                                   input.entrance, &report, input.framedCircles, exteriorOwners, overlays);
    ClampWindowFacades(report, placements, walls, preferredWalls);
    return placements;
}
} // namespace ws
