// Reconcile facade correspondence using signed walls, bay order, and vertical window stacks.
#include "windows/WindowFacadePlacement.h"

namespace ws
{
namespace
{
using WindowBands = std::array<std::vector<size_t>, 2>;

// Find two disjoint, signed bands at one sill height, including angled bays on each side.
std::optional<WindowBands> ParallelWindowBands(std::span<const WindowSurface> panes, Vec3 axis, Vec3 tangent)
{
    WindowBands bands;
    float top = -INFINITY, bottom = INFINITY, shortest = INFINITY;
    float nearPositive = INFINITY, nearNegative = -INFINITY;
    const auto origin = panes.front().center;
    for (size_t index = 0; index < panes.size(); ++index)
    {
        const auto& pane = panes[index];
        const float direction = WindowDot(pane.normal, axis);
        if (std::abs(direction) < .55f)
        {
            return {};
        }
        const float depth = WindowDot(pane.center - origin, axis);
        if (direction > 0)
        {
            nearPositive = std::min(nearPositive, depth);
        }
        else
        {
            nearNegative = std::max(nearNegative, depth);
        }
        bands[direction > 0].push_back(index);
        const float sill = pane.center.z - .5f * pane.height;
        top = std::max(top, sill);
        bottom = std::min(bottom, sill);
        shortest = std::min(shortest, pane.height);
    }
    if (top - bottom > .35f * shortest || nearPositive <= nearNegative)
    {
        return {};
    }
    for (auto& band : bands)
    {
        if (band.size() < 3)
        {
            return {};
        }
        std::sort(band.begin(), band.end(), [&](size_t a, size_t b)
                  { return WindowDot(panes[a].center - panes[b].center, tangent) < 0; });
        const float length = WindowDot(panes[band.back()].center - panes[band.front()].center, tangent);
        if (length <= nearPositive - nearNegative)
        {
            return {};
        }
        for (size_t i = 1; i < band.size(); ++i)
        {
            const auto& before = panes[band[i - 1]];
            const auto& after = panes[band[i]];
            if (WindowDot(after.center - before.center, tangent) < .5f * std::min(before.width, after.width))
            {
                return {};
            }
        }
    }
    return bands;
}

// Require the ordered glazing to agree in facing, shape, and relative spacing on each side.
bool CorrespondingWindowBands(const WindowBands& source, const WindowBands& target,
                              std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                              Vec3 tangent)
{
    for (size_t side = 0; side < source.size(); ++side)
    {
        const auto& first = source[side];
        const auto& second = target[side];
        if (first.size() != second.size())
        {
            return false;
        }
        const auto inOrigin = inside[first.front()].center;
        const auto outOrigin = outside[second.front()].center;
        const float inLength = WindowDot(inside[first.back()].center - inOrigin, tangent);
        const float outLength = WindowDot(outside[second.back()].center - outOrigin, tangent);
        for (size_t i = 0; i < first.size(); ++i)
        {
            const auto& a = inside[first[i]];
            const auto& b = outside[second[i]];
            const float from = WindowDot(a.center - inOrigin, tangent) / inLength;
            const float to = WindowDot(b.center - outOrigin, tangent) / outLength;
            if (WindowDot(a.normal, b.normal) < .75f || WindowShapeDifference(a, b) > .45f ||
                std::abs(from - to) > .1f)
            {
                return false;
            }
        }
    }
    return true;
}
// Match two coherent bands without treating each small change of wall angle as a separate row.
void RefineParallelWindowBands(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                               const WindowMatchReport& report, float scale,
                               std::span<WindowPlacement> placements)
{
    if (inside.size() != outside.size() || inside.size() < 6)
    {
        return;
    }
    float cosine = 0, sine = 0;
    for (const auto& pane : outside)
    {
        cosine += pane.normal.x * pane.normal.x - pane.normal.y * pane.normal.y;
        sine += 2 * pane.normal.x * pane.normal.y;
    }
    const float heading = .5f * std::atan2(sine, cosine);
    const Vec3 axis{std::cos(heading), std::sin(heading), 0};
    const Vec3 tangent{-axis.y, axis.x, 0};
    const auto source = ParallelWindowBands(inside, axis, tangent);
    const auto target = ParallelWindowBands(outside, axis, tangent);
    if (!source || !target || !CorrespondingWindowBands(*source, *target, inside, outside, tangent))
    {
        return;
    }
    for (size_t side = 0; side < source->size(); ++side)
    {
        for (size_t i = 0; i < (*source)[side].size(); ++i)
        {
            const size_t index = (*source)[side][i], counterpart = (*target)[side][i];
            const auto& pane = outside[counterpart];
            const WindowView view{pane.center, pane.normal, scale * WindowOpeningScale(inside[index], pane),
                                  static_cast<int>(counterpart), true};
            StoreRefinedWindowView(index, view, report, placements);
        }
    }
}

// Use the first compatible glazing in the signed projection of a tightly spaced indoor group.
void RefineCompactWindowGroups(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                               const WindowMatchReport& report, std::span<WindowPlacement> placements)
{
    auto views = CurrentWindowViews(report, placements);
    std::vector<bool> claimed(outside.size());
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            claimed[view.target] = true;
        }
    }
    for (const auto run : FacadeRuns(report.interiorRows, inside))
    {
        if (run.size() < 2 ||
            std::any_of(run.begin(), run.end(), [&](size_t index) { return views[index].target >= 0; }))
        {
            continue;
        }
        const auto& first = inside[run.front()];
        const Vec3 tangent{-first.normal.y, first.normal.x, 0};
        bool compact = true;
        for (size_t i = 1; i < run.size(); ++i)
        {
            const auto& pane = inside[run[i]];
            const float gap = WindowDot(pane.center - inside[run[i - 1]].center, tangent);
            compact &= gap > .7f * first.width && gap < 1.5f * first.width &&
                       WindowShapeDifference(pane, first) < .2f;
        }
        if (!compact)
        {
            continue;
        }
        const auto end = inside[run.back()].center - first.center;
        const auto midpoint = first.center + Vec3{.5f * end.x, .5f * end.y, .5f * end.z};
        size_t selected = outside.size();
        float best = INFINITY, runnerUp = INFINITY;
        for (size_t target = 0; target < outside.size(); ++target)
        {
            const auto& pane = outside[target];
            const auto delta = pane.center - midpoint;
            const float depth = WindowDot(delta, first.normal);
            if (claimed[target] || WindowDot(pane.normal, first.normal) < .995f ||
                WindowShapeDifference(pane, first) > .45f || pane.width < .75f * first.width ||
                pane.width > 1.35f * first.width || depth <= 0 || depth > 14 * first.height ||
                std::abs(WindowDot(delta, tangent)) > .55f * pane.width ||
                std::abs(delta.z) > 1.5f * (first.height + pane.height))
            {
                continue;
            }
            const float cost = depth + 2 * std::abs(delta.z);
            if (cost < best)
            {
                runnerUp = selected < outside.size() ? best : runnerUp;
                best = cost;
                selected = target;
            }
            else
            {
                runnerUp = std::min(runnerUp, cost);
            }
        }
        if (selected < outside.size() && runnerUp > best + .5f * first.height)
        {
            claimed[selected] = true;
            StoreSharedWindowSlots(run, selected, outside, report, views, placements);
        }
    }
}

// Locate the closest measured sill on the doorway's signed facade.
const WindowRow* SparseEntranceSill(const WindowRow& source, std::span<const WindowRow> rows, Vec3 entrance)
{
    const Vec3 tangent{-source.normal.y, source.normal.x, 0};
    const float lateral = WindowDot(entrance, tangent);
    if (source.floor != 0 || source.openings.size() < 3 || lateral < source.low || lateral > source.high ||
        std::abs(WindowDot(source.center - entrance, source.normal)) > source.height ||
        std::abs(source.center.z - entrance.z) > source.height)
    {
        return nullptr;
    }
    const WindowRow* closest = nullptr;
    float nearest = 2.5f * source.height;
    for (const auto& target : rows)
    {
        const float depth = WindowDot(target.center - entrance, source.normal);
        if (target.floor == 0 && WindowDot(source.normal, target.normal) > .985f && depth > 0 &&
            depth < nearest && target.low <= source.high && target.high >= source.low &&
            std::abs(target.center.z - entrance.z) < source.height)
        {
            nearest = depth;
            closest = &target;
        }
    }
    return closest && closest->openings.size() == 1 ? closest : nullptr;
}

// Keep the original lateral registration when one exterior sill represents an entire doorway wall.
void FitSparseEntranceSill(const WindowRow& source, const WindowRow& sill,
                           std::span<const WindowSurface> inside, const WindowMatchReport& report,
                           float scale, std::span<WindowPlacement> placements)
{
    for (const auto index : source.openings)
    {
        const auto center = inside[index].center;
        const float depth = WindowDot(sill.center - center, sill.normal);
        const Vec3 point{center.x + depth * sill.normal.x, center.y + depth * sill.normal.y, sill.center.z};
        StoreRefinedWindowView(index, {point, sill.normal, scale, -1, true}, report, placements,
                               WindowPlacementMethod::Projection, true);
    }
}

// Match measured bays in order and interpolate estimates between their actual positions.
void FitFacadeBetweenOpenings(const WindowRow& source, const WindowRow& target,
                              std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                              const WindowMatchReport& report, float scale,
                              std::span<WindowPlacement> placements)
{
    const Vec3 tangent{-source.normal.y, source.normal.x, 0};
    const auto indoorOrigin = inside[source.openings.front()].center;
    const auto outdoorOrigin = outside[target.openings.front()].center;
    const float indoorSpan = WindowDot(inside[source.openings.back()].center - indoorOrigin, tangent);
    const float outdoorSpan = WindowDot(outside[target.openings.back()].center - outdoorOrigin, tangent);
    if (indoorSpan <= 0 || outdoorSpan <= 0)
    {
        return;
    }
    std::vector<size_t> anchors{0};
    for (size_t bay = 1; bay + 1 < target.openings.size(); ++bay)
    {
        const auto center = outside[target.openings[bay]].center;
        const float expected = WindowDot(center - outdoorOrigin, tangent) * indoorSpan / outdoorSpan;
        const size_t last = source.openings.size() - target.openings.size() + bay;
        size_t selected = anchors.back() + 1;
        float nearest = INFINITY;
        for (size_t index = selected; index <= last; ++index)
        {
            const float position = WindowDot(inside[source.openings[index]].center - indoorOrigin, tangent);
            if (std::abs(position - expected) < nearest)
            {
                nearest = std::abs(position - expected);
                selected = index;
            }
        }
        anchors.push_back(selected);
    }
    anchors.push_back(source.openings.size() - 1);
    size_t bay = 0;
    for (size_t i = 0; i < source.openings.size(); ++i)
    {
        const auto index = source.openings[i];
        if (i == anchors[bay])
        {
            const auto counterpart = target.openings[bay++];
            const auto& pane = outside[counterpart];
            StoreRefinedWindowView(index,
                                   {pane.center, pane.normal, scale * WindowOpeningScale(inside[index], pane),
                                    static_cast<int>(counterpart), true},
                                   report, placements, WindowPlacementMethod::Corner);
            continue;
        }
        const auto origin = inside[source.openings[anchors[bay - 1]]].center;
        const auto span = inside[source.openings[anchors[bay]]].center - origin;
        const auto first = outside[target.openings[bay - 1]].center;
        const auto delta = outside[target.openings[bay]].center - first;
        const float fraction = WindowDot(inside[index].center - origin, tangent) / WindowDot(span, tangent);
        const auto point = first + Vec3{fraction * delta.x, fraction * delta.y, fraction * delta.z};
        StoreRefinedWindowView(index, {point, target.normal, scale, -1, true}, report, placements,
                               WindowPlacementMethod::Corner, true);
    }
}

// Confirm that a side opening is behind, and flanks, the measured front row.
bool FlanksEntranceRow(const WindowRow& row, const WindowSurface& pane)
{
    const float setback = WindowDot(row.center - pane.center, row.normal);
    return std::abs(WindowDot(row.normal, pane.normal)) < .2f && setback > 0 && setback < 3.5f * row.height &&
           WindowDot(pane.center - row.center, pane.normal) > 0 &&
           std::abs(pane.center.z - row.center.z) < .4f * row.height;
}
// Carry an upper corner registration down to a nearby row on the same signed wall.
void RegisterLowerFacadeBays(size_t anchor, const WindowRow& upperTarget, size_t upperBay,
                             std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                             const WindowMatchReport& report, float scale,
                             std::span<WindowPlacement> placements)
{
    const auto& reference = inside[anchor];
    const Vec3 tangent{-reference.normal.y, reference.normal.x, 0};
    const float shift = WindowDot(outside[upperBay].center - reference.center, tangent);
    for (const auto& lower : report.interiorRows)
    {
        const auto delta = reference.center - lower.center;
        if (lower.openings.size() < 2 || delta.z < reference.height || delta.z > 3 * reference.height ||
            WindowDot(lower.normal, reference.normal) < .995f ||
            std::abs(WindowDot(delta, reference.normal)) > .2f * reference.height ||
            std::none_of(lower.openings.begin(), lower.openings.end(),
                         [&](size_t index)
                         {
                             return std::abs(WindowDot(inside[index].center - reference.center, tangent)) <
                                    .6f * reference.width;
                         }))
        {
            continue;
        }
        for (const auto& row : report.exteriorRows)
        {
            if (row.floor != lower.floor || WindowDot(row.normal, upperTarget.normal) < .995f ||
                std::abs(WindowDot(row.center - upperTarget.center, row.normal)) > .2f * reference.height)
            {
                continue;
            }
            std::vector<size_t> pairs;
            for (const auto index : lower.openings)
            {
                const auto& source = inside[index];
                size_t selected = outside.size();
                float best = .75f * source.width;
                for (const auto target : row.openings)
                {
                    const auto& pane = outside[target];
                    const float error = std::abs(WindowDot(pane.center - source.center, tangent) - shift);
                    if (error < best && WindowShapeDifference(source, pane) < .6f)
                    {
                        best = error;
                        selected = target;
                    }
                }
                if (selected == outside.size() || (!pairs.empty() && selected == pairs.back()))
                {
                    break;
                }
                pairs.push_back(selected);
            }
            if (pairs.size() != lower.openings.size())
            {
                continue;
            }
            for (size_t i = 0; i < pairs.size(); ++i)
            {
                const auto index = lower.openings[i], target = pairs[i];
                const auto& pane = outside[target];
                StoreRefinedWindowView(index,
                                       {pane.center, pane.normal,
                                        scale * WindowOpeningScale(inside[index], pane),
                                        static_cast<int>(target), true},
                                       report, placements, WindowPlacementMethod::Corner);
            }
            break;
        }
    }
}
// Use a measured return wall to bound a partial exterior row and preserve the indoor order.
void RefineBoundedFacadeRows(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                             const WindowMatchReport& report, float scale,
                             std::span<WindowPlacement> placements)
{
    const auto views = CurrentWindowViews(report, placements);
    for (const auto run : FacadeRuns(report.interiorRows, inside))
    {
        if (run.size() < 3 || (views[run.front()].target < 0) == (views[run.back()].target < 0) ||
            std::count_if(run.begin(), run.end(), [&](size_t index) { return views[index].target < 0; }) != 1)
        {
            continue;
        }
        const bool missingStart = views[run.front()].target < 0;
        const size_t end = missingStart ? run.back() : run.front();
        const auto& edge = inside[end];
        const size_t endTarget = views[end].target;
        const auto matchedRun = missingStart ? run.subspan(1) : run.first(run.size() - 1);
        const size_t nearBay = views[missingStart ? matchedRun[matchedRun.size() - 2] : matchedRun[1]].target;
        const float sign = missingStart ? 1.f : -1.f;
        const Vec3 tangent{-edge.normal.y, edge.normal.x, 0};
        const auto targetRow = std::find_if(
            report.exteriorRows.begin(), report.exteriorRows.end(),
            [&](const WindowRow& row)
            {
                return std::all_of(matchedRun.begin(), matchedRun.end(),
                                   [&](size_t index)
                                   {
                                       return std::find(row.openings.begin(), row.openings.end(),
                                                        views[index].target) != row.openings.end();
                                   });
            });
        if (targetRow == report.exteriorRows.end() || WindowDot(edge.normal, targetRow->normal) < .995f)
        {
            continue;
        }
        float boundary = INFINITY;
        const auto& targetEdge = outside[endTarget];
        for (size_t index = 0; index < inside.size(); ++index)
        {
            if (views[index].target < 0)
            {
                continue;
            }
            const auto& corner = inside[index];
            const auto& exteriorCorner = outside[views[index].target];
            const auto local = corner.center - edge.center;
            const auto remote = exteriorCorner.center - targetEdge.center;
            const float along = sign * WindowDot(local, tangent);
            const float outsideAlong = sign * WindowDot(remote, tangent);
            if (sign * WindowDot(corner.normal, tangent) > .995f &&
                WindowDot(corner.normal, exteriorCorner.normal) > .995f && along > 0 &&
                along < 2 * edge.height && outsideAlong > 0 && outsideAlong < 2 * targetEdge.height &&
                std::abs(local.z) < .3f * edge.height && std::abs(remote.z) < .3f * targetEdge.height &&
                WindowDot(local, edge.normal) < 0 && WindowDot(local, edge.normal) > -3.5f * edge.height &&
                WindowDot(remote, targetEdge.normal) < 0 &&
                WindowDot(remote, targetEdge.normal) > -3.5f * targetEdge.height)
            {
                boundary = std::min(boundary, outsideAlong);
            }
        }
        if (!std::isfinite(boundary))
        {
            continue;
        }
        const float pitch = -sign * WindowDot(outside[nearBay].center - targetEdge.center, tangent);
        const size_t outerBay = views[missingStart ? matchedRun.front() : matchedRun.back()].target;
        const float outerEdge = sign * WindowDot(outside[outerBay].center - targetEdge.center, tangent);
        if (pitch <= 0 || pitch > 3.5f * targetEdge.height)
        {
            continue;
        }
        const auto otherBay = [&](size_t index)
        {
            const float offset = sign * WindowDot(outside[index].center - targetEdge.center, tangent);
            return offset < boundary && offset > outerEdge - pitch &&
                   std::none_of(matchedRun.begin(), matchedRun.end(),
                                [&](size_t pane) { return views[pane].target == static_cast<int>(index); });
        };
        if (std::any_of(targetRow->openings.begin(), targetRow->openings.end(), otherBay))
        {
            continue;
        }
        WindowRow source;
        source.normal = edge.normal;
        source.openings.assign(run.begin(), run.end());
        WindowRow target;
        target.normal = targetRow->normal;
        for (const auto index : matchedRun)
        {
            target.openings.push_back(views[index].target);
        }
        FitFacadeBetweenOpenings(source, target, inside, outside, report, scale, placements);
        RegisterLowerFacadeBays(end, *targetRow, endTarget, inside, outside, report, scale, placements);
    }
}

// Transfer signed facade evidence from a doorway sill to the facade directly above it.
void RefineSparseDoorwayFacade(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                               std::span<const std::uint32_t> exteriorOwners, Vec3 entrance,
                               const WindowMatchReport& report, float scale,
                               std::span<WindowPlacement> placements)
{
    const auto owner = [&](size_t index)
    { return exteriorOwners[report.exteriorOpenings[index].pieces.front()]; };
    auto views = CurrentWindowViews(report, placements);
    for (const auto& ground : report.interiorRows)
    {
        const auto* sill = SparseEntranceSill(ground, report.exteriorRows, entrance);
        if (!sill)
        {
            continue;
        }
        FitSparseEntranceSill(ground, *sill, inside, report, scale, placements);
        const auto building = owner(sill->openings.front());
        for (const auto& upper : report.interiorRows)
        {
            if (upper.floor != ground.floor + 1 || upper.openings.size() < 3 ||
                WindowDot(upper.normal, ground.normal) < .985f ||
                std::abs(WindowDot(upper.center - ground.center, ground.normal)) > .25f * upper.height ||
                std::abs(WindowDot(upper.center - entrance, Vec3{-upper.normal.y, upper.normal.x, 0})) >
                    upper.height)
            {
                continue;
            }
            const WindowRow* front = nullptr;
            float best = .5f * upper.height;
            for (const auto& candidate : report.exteriorRows)
            {
                const float height = std::abs(candidate.center.z - upper.center.z);
                if (candidate.openings.size() >= 2 && candidate.openings.size() < upper.openings.size() &&
                    height < best && WindowDot(candidate.normal, upper.normal) > .985f &&
                    std::all_of(candidate.openings.begin(), candidate.openings.end(),
                                [&](size_t index) { return owner(index) == building; }))
                {
                    front = &candidate;
                    best = height;
                }
            }
            if (!front)
            {
                continue;
            }
            FitFacadeBetweenOpenings(upper, *front, inside, outside, report, scale, placements);
            for (const auto& side : report.interiorRows)
            {
                if (side.floor != upper.floor || side.openings.size() < 2 ||
                    !std::all_of(side.openings.begin(), side.openings.end(),
                                 [&](size_t index) { return FlanksEntranceRow(upper, inside[index]); }))
                {
                    continue;
                }
                std::vector<size_t> targets;
                for (size_t index = 0; index < outside.size(); ++index)
                {
                    if (owner(index) == building && FlanksEntranceRow(*front, outside[index]) &&
                        WindowDot(outside[index].normal, side.normal) > .985f)
                    {
                        targets.push_back(index);
                    }
                }
                if (targets.size() == 1)
                {
                    StoreSharedWindowSlots(side.openings, targets.front(), outside, report, views,
                                           placements);
                }
            }
        }
    }
}

// Identify a shorter pane stacked directly over a measured lower bay on both sides of the portal.
bool StackedRoofBay(const WindowSurface& upper, const WindowSurface& lower, const WindowSurface& upperTarget,
                    const WindowSurface& lowerTarget, Vec3 tangent)
{
    const auto indoor = upper.center - lower.center;
    const auto outdoor = upperTarget.center - lowerTarget.center;
    return indoor.z > upper.height && indoor.z < 5 * upper.height && upper.height < .68f * lower.height &&
           upper.height < .68f * upperTarget.height && outdoor.z > upper.height &&
           WindowDot(upper.normal, lower.normal) > .995f &&
           WindowDot(upperTarget.normal, lowerTarget.normal) > .995f &&
           std::abs(WindowDot(indoor, tangent)) < .4f * upper.width &&
           std::abs(WindowDot(outdoor, tangent)) < .4f * upperTarget.width &&
           std::abs(WindowDot(indoor, upper.normal)) < .3f * upper.height &&
           std::abs(WindowDot(outdoor, upperTarget.normal)) < .3f * upper.height;
}
// Keep the bay established by the lower storey when the exterior also exposes a roof window band.
void RefineRoofWindowBays(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                          std::span<const std::uint32_t> exteriorOwners, const WindowMatchReport& report,
                          float scale, std::span<WindowPlacement> placements)
{
    const auto views = CurrentWindowViews(report, placements);
    const auto owner = [&](size_t index)
    { return exteriorOwners[report.exteriorOpenings[index].pieces.front()]; };
    for (size_t index = 0; index < inside.size(); ++index)
    {
        const auto& source = inside[index];
        if (views[index].target < 0 ||
            placements[report.interiorOpenings[index].pieces.front()].method == WindowPlacementMethod::Curve)
        {
            continue;
        }
        const size_t currentIndex = views[index].target;
        const auto& current = outside[currentIndex];
        const Vec3 tangent{-source.normal.y, source.normal.x, 0};
        if (source.height >= .68f * current.height)
        {
            continue;
        }
        const auto building = owner(currentIndex);
        const WindowSurface* lower = nullptr;
        for (size_t other = 0; other < inside.size(); ++other)
        {
            const int target = views[other].target;
            if (target >= 0 && owner(target) == building &&
                StackedRoofBay(source, inside[other], current, outside[target], tangent) &&
                (!lower || inside[other].center.z > lower->center.z))
            {
                lower = &inside[other];
            }
        }
        if (!lower)
        {
            continue;
        }
        const WindowRow* roof = nullptr;
        float closest = INFINITY;
        float bayPitch = INFINITY;
        for (const auto& row : report.exteriorRows)
        {
            if (WindowDot(current.normal, row.normal) < .995f)
            {
                continue;
            }
            if (std::find(row.openings.begin(), row.openings.end(), currentIndex) != row.openings.end())
            {
                for (const auto bay : row.openings)
                {
                    if (bay != currentIndex)
                    {
                        bayPitch = std::min(
                            bayPitch, std::abs(WindowDot(outside[bay].center - current.center, tangent)));
                    }
                }
            }
            const auto delta = row.center - current.center;
            const float depth = std::abs(WindowDot(delta, current.normal));
            const float score = depth + .5f * delta.z;
            if (row.openings.size() >= 2 && delta.z > .5f * current.height && delta.z < 3 * current.height &&
                depth < .65f * current.height && score < closest &&
                std::all_of(
                    row.openings.begin(), row.openings.end(),
                    [&](size_t bay)
                    {
                        return owner(bay) == building && WindowShapeDifference(source, outside[bay]) < .45f &&
                               outside[bay].height < 1.5f * source.height;
                    }))
            {
                roof = &row;
                closest = score;
            }
        }
        if (!roof || !std::isfinite(bayPitch))
        {
            continue;
        }
        int selected = -1;
        float nearest = .55f * bayPitch;
        for (size_t bay = 0; bay < outside.size(); ++bay)
        {
            const auto& candidate = outside[bay];
            const auto delta = candidate.center - current.center;
            const float error = std::abs(WindowDot(delta, tangent));
            if (owner(bay) == building && WindowDot(candidate.normal, current.normal) > .995f &&
                std::abs(candidate.center.z - roof->center.z) < current.height &&
                std::abs(WindowDot(candidate.center - roof->center, current.normal)) < .5f * current.height &&
                candidate.width > .75f * source.width && candidate.width < 1.25f * source.width &&
                error < nearest)
            {
                nearest = error;
                selected = static_cast<int>(bay);
            }
        }
        // Where the roof band ends, keep the estimated opening's head under
        // the measured band and retain the upper pane's setback from the lower bay.
        const float lateral = WindowDot(current.center, tangent);
        const bool beyondBand = lateral < WindowDot(outside[roof->openings.front()].center, tangent) ||
                                lateral > WindowDot(outside[roof->openings.back()].center, tangent);
        const float drop = beyondBand ? .5f * source.height : 0.f;
        const float depth = WindowDot(roof->center - current.center, current.normal) +
                            WindowDot(source.center - lower->center, source.normal);
        const Vec3 position{current.center.x + depth * current.normal.x,
                            current.center.y + depth * current.normal.y, roof->center.z - drop};
        const WindowView view =
            selected >= 0 ? WindowView{outside[selected].center, outside[selected].normal,
                                       scale * WindowOpeningScale(source, outside[selected]), selected, true}
                          : WindowView{position, roof->normal, scale, -1, true};
        StoreRefinedWindowView(index, view, report, placements, WindowPlacementMethod::Stack, selected < 0);
    }
}

// Measure separation only for near-aligned panes pointing away from each other.
float OpposedWindowDepth(const WindowSurface& a, const WindowSurface& b)
{
    const auto delta = a.center - b.center;
    const Vec3 tangent{-a.normal.y, a.normal.x, 0};
    return WindowDot(a.normal, b.normal) < -.995f &&
                   std::abs(WindowDot(delta, tangent)) < .35f * std::min(a.width, b.width) &&
                   std::abs(delta.z) < .2f * std::min(a.height, b.height)
               ? WindowDot(delta, a.normal)
               : 0.f;
}
// Resolve facing and depth together when two opposing windows have an unambiguous exterior counterpart pair.
void RefineOpposedWindowPairs(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                              std::span<const std::uint32_t> exteriorOwners, const WindowMatchReport& report,
                              float scale, std::span<WindowPlacement> placements)
{
    const auto views = CurrentWindowViews(report, placements);
    const auto owner = [&](size_t index)
    { return exteriorOwners[report.exteriorOpenings[index].pieces.front()]; };
    std::vector<bool> occupied(outside.size());
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            occupied[view.target] = true;
        }
    }
    for (const auto& level : report.interiorLevels)
    {
        const auto exteriorLevel =
            std::find_if(report.exteriorLevels.begin(), report.exteriorLevels.end(),
                         [&](const WindowLevel& item) { return item.floor == level.floor; });
        if (exteriorLevel == report.exteriorLevels.end())
        {
            continue;
        }
        for (size_t first : level.openings)
        {
            const auto& firstPlacement = placements[report.interiorOpenings[first].pieces.front()];
            if (firstPlacement.matched || firstPlacement.method == WindowPlacementMethod::Curve)
            {
                continue;
            }
            const auto& a = inside[first];
            for (size_t second : level.openings)
            {
                const auto& b = inside[second];
                const float depth = OpposedWindowDepth(a, b);
                const auto& secondPlacement = placements[report.interiorOpenings[second].pieces.front()];
                if (first == second || secondPlacement.matched ||
                    secondPlacement.method == WindowPlacementMethod::Curve || depth < 2 * a.width ||
                    depth > 5 * a.width)
                {
                    continue;
                }
                const Vec3 tangent{-a.normal.y, a.normal.x, 0};
                std::pair<size_t, size_t> chosen{};
                float best = INFINITY, runnerUp = INFINITY;
                for (size_t left : exteriorLevel->openings)
                {
                    const auto& front = outside[left];
                    const float lateral = std::abs(WindowDot(front.center - a.center, tangent));
                    if (occupied[left] || WindowDot(a.normal, front.normal) < .995f ||
                        lateral > 1.5f * a.width || front.width < .75f * a.width ||
                        front.width > 1.25f * a.width)
                    {
                        continue;
                    }
                    for (size_t right : exteriorLevel->openings)
                    {
                        const auto& back = outside[right];
                        const float span = OpposedWindowDepth(front, back);
                        if (occupied[right] || owner(left) != owner(right) || span < .65f * depth ||
                            span > 1.45f * depth)
                        {
                            continue;
                        }
                        const float score = lateral / a.width + std::abs(span / depth - 1);
                        if (score < best)
                        {
                            runnerUp = best;
                            best = score;
                            chosen = {left, right};
                        }
                        else
                        {
                            runnerUp = std::min(runnerUp, score);
                        }
                    }
                }
                if (!std::isfinite(best) || runnerUp < best + .2f)
                {
                    continue;
                }
                const std::array pairs{std::pair{first, chosen.first}, std::pair{second, chosen.second}};
                for (const auto& [source, target] : pairs)
                {
                    const auto& pane = outside[target];
                    occupied[target] = true;
                    StoreRefinedWindowView(source,
                                           {pane.center, pane.normal,
                                            scale * WindowOpeningScale(inside[source], pane),
                                            static_cast<int>(target), true},
                                           report, placements, WindowPlacementMethod::Neighborhood);
                }
                break;
            }
        }
    }
}
} // namespace

// Reconcile flat facade correspondences using independent geometric evidence from nearby openings.
void RefineFacadeTopology(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                          std::span<const std::uint32_t> exteriorOwners, Vec3 entrance,
                          const WindowMatchReport& report, float scale, bool allowParallelBands,
                          std::vector<WindowPlacement>& placements)
{
    if (!exteriorOwners.empty())
    {
        RefineAdjacentFacades(inside, outside, exteriorOwners, report, scale, placements);
        RefineRoofWindowBays(inside, outside, exteriorOwners, report, scale, placements);
        RefineOpposedWindowPairs(inside, outside, exteriorOwners, report, scale, placements);
        RefineSparseDoorwayFacade(inside, outside, exteriorOwners, entrance, report, scale, placements);
    }
    RefineBoundedFacadeRows(inside, outside, report, scale, placements);
    RefineCompactWindowGroups(inside, outside, report, placements);
    if (allowParallelBands)
    {
        RefineParallelWindowBands(inside, outside, report, scale, placements);
    }
}
} // namespace ws
