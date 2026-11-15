// Run window correspondence and facade fitting for captured scene geometry.
#include "windows/WindowPlacementRules.h"
#include "windows/WindowFacadePlacement.h"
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

// Test whether two similar openings form consecutive lights on the same wall.
bool AdjacentWindowLight(const WindowSurface& a, const WindowSurface& b)
{
    const auto offset = b.center - a.center;
    const float height = std::min(a.height, b.height), width = std::min(a.width, b.width);
    const float rise = std::abs(offset.z);
    return WindowDot(a.normal, b.normal) >= .999f && std::hypot(offset.x, offset.y) < .15f * width &&
           std::max(a.width, b.width) <= 1.15f * width && std::max(a.height, b.height) <= 1.15f * height &&
           rise >= .95f * height && rise <= 1.2f * height;
}

// Complete an aligned pair of lights when a single measured match chose one of its levels.
void CompleteWindowLightPairs(const WindowMatchReport& report, std::span<WindowPlacement> placements)
{
    auto views = CurrentWindowViews(report, placements);
    std::vector<bool> claimed(report.exteriorOpenings.size());
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            claimed[view.target] = true;
        }
    }
    for (size_t index = 0; index < views.size(); ++index)
    {
        const auto& anchor = views[index];
        if (anchor.target < 0)
        {
            continue;
        }
        const auto& source = report.interiorOpenings[index].surface;
        const auto& target = report.exteriorOpenings[anchor.target].surface;
        std::optional<size_t> sourceNeighbor, targetNeighbor;
        for (size_t neighbor = 0; neighbor < views.size(); ++neighbor)
        {
            if (views[neighbor].valid && views[neighbor].target < 0 &&
                AdjacentWindowLight(source, report.interiorOpenings[neighbor].surface))
            {
                if (sourceNeighbor)
                {
                    sourceNeighbor.reset();
                    break;
                }
                sourceNeighbor = neighbor;
            }
        }
        if (!sourceNeighbor)
        {
            continue;
        }
        for (size_t neighbor = 0; neighbor < claimed.size(); ++neighbor)
        {
            if (!claimed[neighbor] && AdjacentWindowLight(target, report.exteriorOpenings[neighbor].surface))
            {
                if (targetNeighbor)
                {
                    targetNeighbor.reset();
                    break;
                }
                targetNeighbor = neighbor;
            }
        }
        if (!targetNeighbor)
        {
            continue;
        }
        const auto& otherSource = report.interiorOpenings[*sourceNeighbor].surface;
        const auto& otherTarget = report.exteriorOpenings[*targetNeighbor].surface;
        const auto& anchorPlacement = placements[report.interiorOpenings[index].pieces.front()];
        if (anchorPlacement.registeredFacade || anchorPlacement.method == WindowPlacementMethod::Curve ||
            std::abs(source.height / anchor.scale - target.height) > .15f * target.height ||
            std::abs(source.width / anchor.scale - target.width) > .15f * target.width)
        {
            continue;
        }
        const size_t originalTarget = static_cast<size_t>(anchor.target);
        size_t first = originalTarget, second = *targetNeighbor;
        if ((source.center.z < otherSource.center.z) != (target.center.z < otherTarget.center.z))
        {
            std::swap(first, second);
        }
        for (const auto& [inside, outside] : {std::pair{index, first}, std::pair{*sourceNeighbor, second}})
        {
            const auto& interior = report.interiorOpenings[inside].surface;
            const auto& exterior = report.exteriorOpenings[outside].surface;
            views[inside] = {exterior.center, exterior.normal, WindowOpeningScale(interior, exterior),
                             static_cast<int>(outside), true};
            StoreRefinedWindowView(inside, views[inside], report, placements);
        }
        claimed[*targetNeighbor] = true;
    }
}

// Identify a measured pane just in front of a fitted neighborhood estimate.
bool CoversEstimatedWindow(const WindowSurface& source, const WindowView& view, const WindowSurface& target)
{
    const float width = source.width / view.scale, height = source.height / view.scale;
    const auto delta = target.center - view.center;
    const Vec3 tangent{-view.normal.y, view.normal.x, 0};
    const float depth = WindowDot(delta, view.normal);
    return WindowDot(view.normal, target.normal) >= .995f && depth >= 0 && depth <= 32.f &&
           std::abs(WindowDot(delta, tangent)) <= .1f * width && std::abs(delta.z) <= .1f * height &&
           std::abs(target.width - width) <= .1f * width && std::abs(target.height - height) <= .1f * height;
}

// Replace an estimate only when the same-sized exterior opening is unclaimed and unambiguous on both sides.
void CompleteEstimatedWindowPairs(const WindowMatchReport& report, std::span<WindowPlacement> placements)
{
    const auto views = CurrentWindowViews(report, placements);
    const auto& exterior = report.exteriorOpenings;
    std::vector<bool> claimed(exterior.size());
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            claimed[view.target] = true;
        }
    }
    std::vector<std::optional<size_t>> matches(views.size());
    std::vector<size_t> contenders(exterior.size());
    for (size_t index = 0; index < views.size(); ++index)
    {
        const auto& view = views[index];
        const auto& opening = report.interiorOpenings[index];
        const auto& placement = placements[opening.pieces.front()];
        if (!view.valid || view.scale <= 0 || view.target >= 0 || placement.registeredFacade ||
            placement.method != WindowPlacementMethod::Neighborhood)
        {
            continue;
        }
        size_t count = 0;
        for (size_t target = 0; target < exterior.size(); ++target)
        {
            if (!claimed[target] && CoversEstimatedWindow(opening.surface, view, exterior[target].surface))
            {
                ++contenders[target];
                matches[index] = target;
                ++count;
            }
        }
        if (count != 1)
        {
            matches[index].reset();
        }
    }
    for (size_t index = 0; index < matches.size(); ++index)
    {
        if (matches[index] && contenders[*matches[index]] == 1)
        {
            const auto target = *matches[index];
            const auto& source = report.interiorOpenings[index].surface;
            const auto& pane = exterior[target].surface;
            const WindowView view{pane.center, pane.normal, WindowOpeningScale(source, pane),
                                  static_cast<int>(target), true};
            StoreRefinedWindowView(index, view, report, placements);
        }
    }
}
} // namespace

// Run the same complete placement pipeline for live geometry and numeric replays.
std::vector<WindowPlacement> PlaceWindows(const WindowPlacementInput& input, WindowMatchReport& report,
                                          FacadeMeshes walls, FacadeMeshes preferredWalls,
                                          FacadeMeshes facadeDetails)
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
    CompleteWindowLightPairs(report, placements);
    CompleteEstimatedWindowPairs(report, placements);
    ClampWindowFacades(report, placements, walls, preferredWalls, facadeDetails);
    return placements;
}
} // namespace ws
