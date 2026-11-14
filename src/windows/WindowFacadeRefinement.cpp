// Reconcile geometric evidence that the first pass misses when buildings have different layouts.
#include "windows/WindowFacadePlacement.h"

namespace ws
{
namespace
{
// Measure agreement along the wall and in height without treating setback as a sideways error.
float ProjectedWindowCost(const WindowSurface& source, const WindowSurface& target)
{
    const auto delta = target.center - source.center;
    const Vec3 tangent{-source.normal.y, source.normal.x, 0};
    const float width = std::max(source.width, target.width);
    const float height = std::max(source.height, target.height);
    const float lateral = WindowDot(delta, tangent) / width;
    const float vertical = delta.z / height;
    const float setback = std::abs(WindowDot(delta, source.normal)) / (width + height);
    return lateral * lateral + vertical * vertical + .15f * std::log1p(setback);
}

} // namespace

// Split a row where two rooms on the same plane are separated by an empty span or a step.
std::vector<std::span<const size_t>> FacadeRuns(std::span<const WindowRow> rows,
                                                std::span<const WindowSurface> surfaces)
{
    std::vector<std::span<const size_t>> runs;
    for (const auto& row : rows)
    {
        const std::span<const size_t> indices(row.openings);
        size_t first = 0;
        for (size_t i = 1; i <= indices.size(); ++i)
        {
            if (i < indices.size())
            {
                const auto& a = surfaces[indices[i - 1]];
                const auto& b = surfaces[indices[i]];
                const float height = std::max(a.height, b.height);
                const auto gap = b.center - a.center;
                if (std::hypot(gap.x, gap.y) <= std::max(5 * height, 10 * std::max(a.width, b.width)) &&
                    std::abs(WindowDot(gap, row.normal)) <= std::max(12.f, .18f * height) &&
                    std::abs(gap.z) <= .45f * height && WindowDot(a.normal, b.normal) >= .995f)
                {
                    continue;
                }
            }
            runs.push_back(indices.subspan(first, i - first));
            first = i;
        }
    }
    return runs;
}

// Publish a geometry-based refinement for the complete physical opening.
void StoreRefinedWindowView(size_t index, const WindowView& view, const WindowMatchReport& report,
                            std::span<WindowPlacement> placements,
                            WindowPlacementMethod method, bool registeredFacade)
{
    const auto& opening = report.interiorOpenings[index];
    const auto& source = opening.surface;
    auto placement = placements[opening.pieces.front()];
    placement.portal = UprightWindowPortal(source.center, view.center,
                                           {-source.normal.x, -source.normal.y, 0}, view.normal, view.scale);
    placement.valid = true;
    placement.matched = view.target >= 0;
    placement.estimated = !placement.matched;
    placement.exterior =
        placement.matched ? static_cast<int>(report.exteriorOpenings[view.target].pieces.front()) : -1;
    placement.exteriorRow = -1;
    placement.exteriorFloor = -1;
    placement.method = method;
    placement.registeredFacade = registeredFacade;
    placement.facadeOffset = placement.slotOffset = {};
    for (size_t row = 0; placement.matched && row < report.exteriorRows.size(); ++row)
    {
        const auto& candidate = report.exteriorRows[row];
        if (std::find(candidate.openings.begin(), candidate.openings.end(),
                      static_cast<size_t>(view.target)) != candidate.openings.end())
        {
            placement.exteriorRow = static_cast<int>(row);
            placement.exteriorFloor = candidate.floor;
            break;
        }
    }
    for (const auto piece : opening.pieces)
    {
        placements[piece] = placement;
    }
}

namespace
{
// Extract regular runs on one wall plane, breaking at a setback or a missing bay.
std::vector<std::span<const size_t>> RegularWindowRuns(std::span<const WindowRow> rows,
                                                       std::span<const WindowSurface> surfaces)
{
    std::vector<std::span<const size_t>> runs;
    for (const auto& row : rows)
    {
        const std::span<const size_t> openings(row.openings);
        const Vec3 tangent{-row.normal.y, row.normal.x, 0};
        size_t first = 0;
        float pitch = 0;
        for (size_t i = 1; i <= openings.size(); ++i)
        {
            if (i < openings.size())
            {
                const auto& a = surfaces[openings[i - 1]];
                const auto& b = surfaces[openings[i]];
                const auto delta = b.center - a.center;
                const float gap = WindowDot(delta, tangent);
                if (gap > 0 && (!pitch || (gap >= .75f * pitch && gap <= 1.33f * pitch)) &&
                    WindowDot(a.normal, b.normal) > .995f &&
                    std::abs(WindowDot(delta, row.normal)) < std::max(4.f, .08f * a.height) &&
                    std::abs(delta.z) < .25f * a.height && WindowShapeDifference(a, b) < .25f)
                {
                    pitch = gap;
                    continue;
                }
            }
            if (i - first >= 3)
            {
                runs.push_back(openings.subspan(first, i - first));
            }
            first = i;
            pitch = 0;
        }
    }
    return runs;
}

// Score a repeat pattern using physical wall coordinates and a shared spacing ratio.
float WindowRunCost(std::span<const size_t> sourceRun, std::span<const size_t> targetRun,
                    std::span<const WindowSurface> inside, std::span<const WindowSurface> outside)
{
    const auto& a = inside[sourceRun.front()];
    const auto& b = outside[targetRun.front()];
    const Vec3 tangent{-a.normal.y, a.normal.x, 0};
    const auto spanA = inside[sourceRun.back()].center - a.center;
    const auto spanB = outside[targetRun.back()].center - b.center;
    const float widthA = WindowDot(spanA, tangent), widthB = WindowDot(spanB, tangent);
    const float pitchRatio = widthB / widthA;
    const float height = std::max(a.height, b.height);
    const auto delta = b.center - a.center + Vec3{.5f * (spanB.x - spanA.x), .5f * (spanB.y - spanA.y), 0};
    const float shape = WindowShapeDifference(a, b);
    if (WindowDot(a.normal, b.normal) < .995f || pitchRatio < .35f || pitchRatio > 2.5f || shape > .45f ||
        std::abs(delta.z) > 1.4f * height || b.height > 1.75f * a.height || a.height > 1.75f * b.height)
    {
        return INFINITY;
    }
    const float lateral = std::abs(WindowDot(delta, tangent)) / (widthA + a.width);
    const float setback = std::abs(WindowDot(delta, a.normal)) / (widthA + height);
    return lateral + .45f * std::abs(delta.z) / height + .25f * std::log1p(setback) + .35f * shape +
           .2f * std::abs(std::log(pitchRatio));
}

// Protect bays already claimed by a complete, ordered row on the same storey.
std::vector<bool> EstablishedWindowBays(std::span<const WindowSurface> inside,
                                        std::span<const WindowSurface> outside,
                                        std::span<const WindowView> views, const WindowMatchReport& report,
                                        std::span<const WindowPlacement> placements)
{
    std::vector<bool> established(outside.size());
    for (const auto& row : report.interiorRows)
    {
        if (row.openings.size() < 2)
        {
            continue;
        }
        const auto firstPiece = report.interiorOpenings[row.openings.front()].pieces.front();
        const auto targetRow = static_cast<size_t>(placements[firstPiece].exteriorRow);
        if (targetRow >= report.exteriorRows.size())
        {
            continue;
        }
        const auto& target = report.exteriorRows[targetRow];
        if (row.floor != target.floor || WindowDot(row.normal, target.normal) < .995f ||
            !std::equal(row.openings.begin(), row.openings.end(), target.openings.begin(),
                        target.openings.end(),
                        [&](size_t source, size_t exterior)
                        {
                            const auto& a = inside[source];
                            const auto& b = outside[exterior];
                            return views[source].target == static_cast<int>(exterior) &&
                                   WindowShapeDifference(a, b) < .45f && a.height < 1.6f * b.height &&
                                   b.height < 1.6f * a.height;
                        }))
        {
            continue;
        }
        for (const auto bay : target.openings)
        {
            established[bay] = true;
        }
    }
    return established;
}
} // namespace

// Repair isolated bad fits with distinctive glazing at the projected sill and wall coordinate.
void RefineProjectedWindowViews(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                                std::span<const WindowSurface> pieces, Vec3 entrance,
                                const std::vector<bool>& curved, const std::vector<bool>& reserved,
                                const WindowMatchReport& report, float scale,
                                std::vector<WindowPlacement>& placements)
{
    struct Proposal
    {
        float cost;
        size_t source, target;
    };
    auto views = CurrentWindowViews(report, placements);
    const auto established = EstablishedWindowBays(inside, outside, views, report, placements);
    std::vector<int> claims(outside.size(), -1);
    std::vector<Proposal> proposals;
    for (size_t i = 0; i < views.size(); ++i)
    {
        const auto& view = views[i];
        if (view.target >= 0)
        {
            claims[view.target] = static_cast<int>(i);
        }
        if (curved[i] || !view.valid)
        {
            continue;
        }
        const auto& source = inside[i];
        const auto offset = source.center - entrance;
        const Vec3 tangent{-source.normal.y, source.normal.x, 0};
        const float distanceFromDoor = std::hypot(offset.x, offset.y);
        auto current = source;
        current.center = view.center;
        const float prior = ProjectedWindowCost(source, current);
        float best = .8f, runnerUp = INFINITY;
        size_t selected = outside.size();
        for (size_t j = 0; j < outside.size(); ++j)
        {
            if (established[j] && view.target != static_cast<int>(j))
            {
                continue;
            }
            const auto& target = outside[j];
            float shape = WindowShapeDifference(source, target);
            for (const auto piece : report.interiorOpenings[i].pieces)
            {
                shape = std::min(shape, WindowShapeDifference(pieces[piece], target));
            }
            if (reserved[j] || WindowDot(source.normal, target.normal) < .97f || shape > .75f ||
                target.height < .5f * source.height || target.height > 2 * source.height)
            {
                continue;
            }
            const auto delta = target.center - source.center;
            const float setback = std::abs(WindowDot(delta, source.normal));
            const auto currentDelta = view.center - source.center;
            // Keep a supported sill on its side of a courtyard instead of
            // crossing to a farther parallel wall for a tighter lateral fit.
            if (view.target >= 0 && std::abs(currentDelta.z) <= .6f * source.height &&
                setback > std::abs(WindowDot(currentDelta, source.normal)) + source.height)
            {
                continue;
            }
            if (std::abs(WindowDot(delta, tangent)) > .65f * std::max(source.width, target.width) ||
                std::abs(delta.z) > .6f * std::max(source.height, target.height) ||
                setback > std::max(12 * target.height, 1.25f * distanceFromDoor))
            {
                continue;
            }
            const float cost = ProjectedWindowCost(source, target) + .15f * shape;
            if (cost < best)
            {
                runnerUp = selected < outside.size() ? best : runnerUp;
                best = cost;
                selected = j;
            }
            else
            {
                runnerUp = std::min(runnerUp, cost);
            }
        }
        if (selected < outside.size() && static_cast<int>(selected) != view.target &&
            runnerUp > best + .12f && prior > best + .5f)
        {
            proposals.push_back({best, i, selected});
        }
    }
    std::sort(proposals.begin(), proposals.end(),
              [](const Proposal& a, const Proposal& b) { return a.cost < b.cost; });
    std::vector<bool> changed(inside.size()), anchors(inside.size());
    for (const auto proposal : proposals)
    {
        auto& view = views[proposal.source];
        const auto& target = outside[proposal.target];
        if (const int other = claims[proposal.target]; other >= 0)
        {
            if (curved[other] || anchors[other] ||
                ProjectedWindowCost(inside[other], target) <= proposal.cost + .5f)
            {
                continue;
            }
            const auto& source = inside[other];
            const float depth = WindowDot(target.center - source.center, target.normal);
            views[other] = {source.center + Vec3{target.normal.x * depth, target.normal.y * depth, 0},
                            target.normal, scale, -1, true};
            changed[other] = true;
        }
        if (view.target >= 0 && claims[view.target] == static_cast<int>(proposal.source))
        {
            claims[view.target] = -1;
        }
        claims[proposal.target] = static_cast<int>(proposal.source);
        view = {target.center, target.normal, scale * WindowOpeningScale(inside[proposal.source], target),
                static_cast<int>(proposal.target), true};
        changed[proposal.source] = anchors[proposal.source] = true;
    }
    for (const auto& row : report.interiorRows)
    {
        for (const auto i : row.openings)
        {
            const auto& source = inside[i];
            if (views[i].target >= 0 || anchors[i])
            {
                continue;
            }
            const Vec3 tangent{-source.normal.y, source.normal.x, 0};
            if (views[i].valid &&
                std::abs(WindowDot(views[i].center - source.center, tangent)) < source.width)
            {
                continue;
            }
            float nearest = 64 * source.height * source.height;
            for (const auto anchor : row.openings)
            {
                const auto& reference = inside[anchor];
                const float distance = Distance2(source.center, reference.center);
                if (!anchors[anchor] || distance >= nearest ||
                    std::abs(WindowDot(source.center - reference.center, source.normal)) > 16)
                {
                    continue;
                }
                const auto& measured = views[anchor];
                const float depth = WindowDot(measured.center - source.center, measured.normal);
                views[i] = {source.center + Vec3{measured.normal.x * depth, measured.normal.y * depth,
                                                 measured.center.z - reference.center.z},
                            measured.normal, measured.scale, -1, true};
                nearest = distance;
                changed[i] = true;
            }
        }
    }
    for (size_t i = 0; i < views.size(); ++i)
    {
        if (!changed[i])
        {
            continue;
        }
        StoreRefinedWindowView(i, views[i], report, placements, WindowPlacementMethod::Projection);
    }
}

// Recover a repeated window run when its existing assignments scatter across walls or levels.
void RefineRegularWindowRuns(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                             const std::vector<bool>& curved, const WindowMatchReport& report, float scale,
                             std::vector<WindowPlacement>& placements)
{
    const auto sourceRuns = RegularWindowRuns(report.interiorRows, inside);
    const auto targetRuns = RegularWindowRuns(report.exteriorRows, outside);
    auto views = CurrentWindowViews(report, placements);
    for (const auto source : sourceRuns)
    {
        const auto first = views[source.front()];
        if (first.target >= 0 &&
            std::all_of(source.begin(), source.end(),
                        [&](size_t i)
                        {
                            const auto& view = views[i];
                            const auto delta = view.center - first.center;
                            return view.target >= 0 && WindowDot(view.normal, first.normal) > .995f &&
                                   std::abs(WindowDot(delta, first.normal)) < .2f * inside[i].height &&
                                   std::abs(delta.z) < .25f * inside[i].height;
                        }))
        {
            continue;
        }
        std::span<const size_t> best;
        float cost = 1.f, runnerUp = INFINITY;
        for (const auto run : targetRuns)
        {
            for (size_t start = 0; start + source.size() <= run.size(); ++start)
            {
                const auto target = run.subspan(start, source.size());
                const float candidate = WindowRunCost(source, target, inside, outside);
                if (candidate < cost)
                {
                    runnerUp = best.empty() ? runnerUp : cost;
                    cost = candidate;
                    best = target;
                }
                else
                {
                    runnerUp = std::min(runnerUp, candidate);
                }
            }
        }
        if (best.empty() || runnerUp < cost + .1f)
        {
            continue;
        }
        // Two measured openings can already identify the near side of a courtyard.
        // Do not abandon it for a more complete row farther along the same sightline.
        const auto& anchor = inside[source.front()];
        const float targetDepth =
            std::abs(WindowDot(outside[best.front()].center - anchor.center, anchor.normal));
        std::optional<float> nearDepth;
        bool supportedWall = false;
        for (const auto index : source)
        {
            const auto& view = views[index];
            const auto delta = view.center - inside[index].center;
            const float depth = WindowDot(delta, anchor.normal);
            if (view.target >= 0 && std::abs(delta.z) < .6f * anchor.height &&
                std::abs(depth) + anchor.height < targetDepth &&
                WindowDot(view.normal, anchor.normal) > .995f)
            {
                if (nearDepth && std::abs(depth - *nearDepth) < .2f * anchor.height)
                {
                    supportedWall = true;
                    break;
                }
                nearDepth = depth;
            }
        }
        if (supportedWall)
        {
            continue;
        }
        std::vector<std::pair<size_t, size_t>> displaced;
        bool usable = true;
        for (size_t i = 0; i < views.size() && usable; ++i)
        {
            if (views[i].target < 0 || std::find(source.begin(), source.end(), i) != source.end())
            {
                continue;
            }
            const auto target = std::find(best.begin(), best.end(), static_cast<size_t>(views[i].target));
            if (target != best.end())
            {
                const auto& pane = outside[*target];
                const auto& alternative = inside[source[target - best.begin()]];
                usable = !curved[i] &&
                         (std::abs(pane.center.z - inside[i].center.z) >
                              std::abs(pane.center.z - alternative.center.z) + .5f * pane.height ||
                          ProjectedWindowCost(inside[i], pane) > ProjectedWindowCost(alternative, pane) + 1);
                displaced.emplace_back(i, *target);
            }
        }
        if (!usable)
        {
            continue;
        }
        for (const auto& [index, target] : displaced)
        {
            const auto& anchor = outside[target];
            const auto position = inside[index].center;
            const float depth = WindowDot(anchor.center - position, anchor.normal);
            views[index] = {position + Vec3{anchor.normal.x * depth, anchor.normal.y * depth, 0},
                            anchor.normal, scale, -1, true};
            StoreRefinedWindowView(index, views[index], report, placements);
        }
        for (size_t i = 0; i < source.size(); ++i)
        {
            const auto& target = outside[best[i]];
            views[source[i]] = {target.center, target.normal,
                                scale * WindowOpeningScale(inside[source[i]], target),
                                static_cast<int>(best[i]), true};
            StoreRefinedWindowView(source[i], views[source[i]], report, placements);
        }
    }
}

// Continue a measured lower facade to its upper row, without borrowing another wing's storeys.
void RefineWindowStackTops(const std::vector<WindowOpening>& raw, std::span<const WindowSurface> inside,
                           std::span<const WindowSurface> outside,
                           std::span<const std::uint32_t> exteriorOwners, const WindowMatchReport& report,
                           float scale, std::vector<WindowPlacement>& placements)
{
    if (exteriorOwners.empty())
    {
        return;
    }
    const auto ownerOf = [&](size_t index)
    { return exteriorOwners[report.exteriorOpenings[index].pieces.front()]; };
    auto views = CurrentWindowViews(report, placements);
    const auto runs = RegularWindowRuns(report.interiorRows, inside);
    for (const auto run : runs)
    {
        WindowRow source;
        source.normal = inside[run.front()].normal;
        source.openings.assign(run.begin(), run.end());
        SummarizeWindowRow(source, raw);
        const Vec3 tangent{-source.normal.y, source.normal.x, 0};
        std::optional<size_t> lower;
        float nearest = INFINITY;
        for (size_t i = 0; i < inside.size(); ++i)
        {
            const auto& anchor = inside[i];
            const auto delta = source.center - anchor.center;
            const auto& placement = placements[report.interiorOpenings[i].pieces.front()];
            if (views[i].target < 0 || placement.method != WindowPlacementMethod::Projection ||
                delta.z < source.height || delta.z > 4 * source.height ||
                WindowDot(anchor.normal, source.normal) < .995f ||
                std::abs(WindowDot(delta, source.normal)) > .2f * source.height)
            {
                continue;
            }
            const float position = WindowDot(anchor.center, tangent);
            if (position >= source.low && position <= source.high && delta.z < nearest)
            {
                lower = i;
                nearest = delta.z;
            }
        }
        if (!lower)
        {
            continue;
        }
        // Only infer the top of a stack. An intervening interior storey has
        // no reason to claim the highest exterior row.
        if (std::any_of(inside.begin(), inside.end(),
                        [&](const auto& pane)
                        {
                            const float position = WindowDot(pane.center, tangent);
                            return pane.center.z > source.center.z + source.height &&
                                   position >= source.low && position <= source.high &&
                                   WindowDot(pane.normal, source.normal) > .995f &&
                                   std::abs(WindowDot(pane.center - source.center, source.normal)) <=
                                       .2f * source.height;
                        }))
        {
            continue;
        }
        const auto& reference = views[*lower];
        const auto owner = ownerOf(reference.target);
        const auto onOwner =
            std::count_if(run.begin(), run.end(), [&](size_t i)
                          { return views[i].target >= 0 && ownerOf(views[i].target) == owner; });
        if (!owner || 2 * static_cast<size_t>(onOwner) >= run.size())
        {
            continue;
        }
        std::vector<bool> occupied(outside.size());
        for (size_t i = 0; i < views.size(); ++i)
        {
            if (views[i].target >= 0 && std::find(run.begin(), run.end(), i) == run.end())
            {
                occupied[views[i].target] = true;
            }
        }
        const float registration = WindowDot(reference.center - inside[*lower].center, tangent);
        const float reach = .5f * (source.high - source.low);
        WindowRow highest;
        for (const auto& row : report.exteriorRows)
        {
            const float rise = row.center.z - reference.center.z;
            if (rise < .5f * nearest || rise > 2 * nearest || WindowDot(row.normal, source.normal) < .995f)
            {
                continue;
            }
            WindowRow candidate;
            candidate.normal = row.normal;
            for (const auto index : row.openings)
            {
                const auto& pane = outside[index];
                const float position = WindowDot(pane.center, tangent) - registration;
                if (occupied[index] || ownerOf(index) != owner || position < source.low - reach ||
                    position > source.high + reach ||
                    WindowShapeDifference(pane, inside[run.front()]) > .5f ||
                    pane.height < .67f * source.height || pane.height > 1.5f * source.height)
                {
                    continue;
                }
                candidate.openings.push_back(index);
            }
            if (candidate.openings.size() >= 2)
            {
                SummarizeWindowRow(candidate, report.exteriorOpenings);
                if (highest.openings.empty() || candidate.center.z > highest.center.z)
                {
                    highest = std::move(candidate);
                }
            }
        }
        if (highest.openings.empty())
        {
            continue;
        }
        const auto match = AlignWindowRow(source, highest, raw, report.exteriorOpenings);
        if (std::count_if(match.matches.begin(), match.matches.end(), [](int index) { return index >= 0; }) <
            2)
        {
            continue;
        }
        const Vec3 right{-highest.normal.y, highest.normal.x, 0};
        for (size_t i = 0; i < run.size(); ++i)
        {
            const auto index = run[i];
            const auto& pane = inside[index];
            const int pair = match.matches[i];
            if (pair >= 0)
            {
                const auto target = highest.openings[pair];
                const auto& destination = outside[target];
                views[index] = {destination.center, destination.normal,
                                scale * WindowOpeningScale(pane, destination), static_cast<int>(target),
                                true};
            }
            else
            {
                const float fraction =
                    (WindowDot(pane.center, tangent) - source.low) / (source.high - source.low);
                const float along = highest.low + fraction * (highest.high - highest.low);
                const float shift = along - WindowDot(highest.center, right);
                views[index] = {highest.center + Vec3{shift * right.x, shift * right.y, 0}, highest.normal,
                                scale * pane.height / highest.height, -1, true};
            }
            StoreRefinedWindowView(index, views[index], report, placements, WindowPlacementMethod::Stack);
        }
    }
}

// Give repeated windows equal slots around the center of their shared exterior aperture.
void StoreSharedWindowSlots(std::span<const size_t> run, size_t target,
                                   std::span<const WindowSurface> outside, const WindowMatchReport& report,
                                   std::vector<WindowView>& views, std::span<WindowPlacement> placements)
{
    const auto& pane = outside[target];
    for (size_t position = 0; position < run.size(); ++position)
    {
        const auto index = run[position];
        const auto& opening = report.interiorOpenings[index];
        const auto& source = opening.surface;
        const auto slot = SharedWindowSlot(source, pane, position, run.size());
        views[index] = {pane.center, pane.normal, slot.scale, static_cast<int>(target), true};
        StoreRefinedWindowView(index, views[index], report, placements, WindowPlacementMethod::Corner);
        for (const auto piece : opening.pieces)
        {
            placements[piece].facadeOffset = placements[piece].slotOffset = slot.offset;
            placements[piece].registeredFacade = true;
        }
    }
}

// Transfer the translation of a measured corner without rotating neighboring windows onto its face.
void RefineAdjacentFacades(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                           std::span<const std::uint32_t> exteriorOwners, const WindowMatchReport& report,
                           float scale, std::vector<WindowPlacement>& placements)
{
    const auto runs = FacadeRuns(report.interiorRows, inside);
    auto views = CurrentWindowViews(report, placements);
    const auto original = views;
    const auto ownerOf = [&](size_t target)
    { return exteriorOwners[report.exteriorOpenings[target].pieces.front()]; };
    std::vector<size_t> anchors;
    for (size_t i = 0; i < inside.size(); ++i)
    {
        const auto method = placements[report.interiorOpenings[i].pieces.front()].method;
        if (views[i].target < 0)
        {
            continue;
        }
        bool corroborated = method == WindowPlacementMethod::Stack || method == WindowPlacementMethod::Projection;
        const auto& source = inside[i];
        const auto shift = views[i].center - source.center;
        for (size_t other = 0; !corroborated && other < inside.size(); ++other)
        {
            const auto& peer = inside[other];
            const auto delta = source.center - peer.center;
            if (views[other].target >= 0 && views[other].target != views[i].target &&
                ownerOf(views[other].target) == ownerOf(views[i].target) &&
                WindowDot(source.normal, peer.normal) > .995f && std::abs(delta.z) < .25f * source.height &&
                std::abs(WindowDot(delta, source.normal)) < .15f * source.height &&
                Distance2(source.center, peer.center) < 25 * source.height * source.height &&
                Distance2(views[other].center - peer.center, shift) < source.width * source.width)
            {
                corroborated = true;
            }
        }
        if (corroborated)
        {
            anchors.push_back(i);
        }
    }
    for (const auto run : runs)
    {
        const auto& first = inside[run.front()];
        if (run.size() > 3 ||
            Distance2(first.center, inside[run.back()].center) > 9 * first.height * first.height)
        {
            continue;
        }
        std::optional<size_t> anchor;
        float closest = INFINITY;
        for (const auto index : anchors)
        {
            const auto& source = inside[index];
            const auto& target = original[index];
            const float height = std::max(first.height, source.height);
            if (std::abs(WindowDot(first.normal, source.normal)) > .25f ||
                std::abs(first.center.z - source.center.z) > .35f * height ||
                Distance2(source.center, target.center) < 4 * height * height)
            {
                continue;
            }
            for (const auto member : run)
            {
                const float distance = Distance2(inside[member].center, source.center);
                if (distance < closest && distance < 8 * height * height)
                {
                    closest = distance;
                    anchor = index;
                }
            }
        }
        if (!anchor)
        {
            continue;
        }
        const auto& origin = inside[*anchor];
        const auto& reference = original[*anchor];
        const auto translation = reference.center - origin.center;
        const Vec3 tangent{-first.normal.y, first.normal.x, 0};
        const auto error = [&](size_t index)
        {
            const auto delta = views[index].center - (inside[index].center + translation);
            return !views[index].valid || views[index].target < 0 || WindowDot(views[index].normal, first.normal) < .95f ||
                   std::abs(delta.z) > .8f * first.height ||
                   std::abs(WindowDot(delta, first.normal)) > 2 * first.width;
        };
        if (!std::all_of(run.begin(), run.end(), error))
        {
            continue;
        }
        const auto owner = ownerOf(reference.target);
        std::vector<size_t> candidates;
        for (size_t i = 0; owner && i < outside.size(); ++i)
        {
            const auto& target = outside[i];
            if (ownerOf(i) != owner || WindowDot(first.normal, target.normal) < .97f ||
                WindowShapeDifference(first, target) > .5f || target.height < .65f * first.height ||
                target.height > 1.6f * first.height)
            {
                continue;
            }
            for (const auto index : run)
            {
                const auto delta = target.center - (inside[index].center + translation);
                if (std::abs(delta.z) <= .55f * target.height &&
                    std::abs(WindowDot(delta, first.normal)) <= target.width &&
                    std::abs(WindowDot(delta, tangent)) <= target.width)
                {
                    candidates.push_back(i);
                    break;
                }
            }
        }
        if (candidates.size() == 1)
        {
            const auto target = candidates.front();
            bool reserved = false;
            for (size_t i = 0; i < views.size(); ++i)
            {
                if (views[i].target != static_cast<int>(target) ||
                    std::find(run.begin(), run.end(), i) != run.end())
                {
                    continue;
                }
                const auto method = placements[report.interiorOpenings[i].pieces.front()].method;
                if (method == WindowPlacementMethod::Stack || method == WindowPlacementMethod::Corner ||
                    method == WindowPlacementMethod::Curve ||
                    Distance2(inside[i].center, outside[target].center) < first.height * first.height)
                {
                    reserved = true;
                    break;
                }
            }
            if (!reserved)
            {
                for (size_t i = 0; i < views.size(); ++i)
                {
                    if (views[i].target == static_cast<int>(target) &&
                        std::find(run.begin(), run.end(), i) == run.end())
                    {
                        const auto& pane = outside[target];
                        const float depth = WindowDot(pane.center - inside[i].center, pane.normal);
                        views[i] = {inside[i].center + Vec3{depth * pane.normal.x, depth * pane.normal.y, 0},
                                    pane.normal, scale, -1, true};
                        StoreRefinedWindowView(i, views[i], report, placements);
                    }
                }
                StoreSharedWindowSlots(run, target, outside, report, views, placements);
                continue;
            }
        }
        // An unmatched corner still belongs at the translated height and on its own outward wall.
        if (candidates.empty())
        {
            for (const auto index : run)
            {
                views[index] = {inside[index].center + translation, inside[index].normal, scale, -1, true};
                StoreRefinedWindowView(index, views[index], report, placements,
                                       WindowPlacementMethod::Corner);
            }
        }
    }
}

namespace
{
struct FacadeTrack
{
    std::span<const size_t> sources;
    size_t row{};
};

// Identify the exterior wall and storey already supported by the members of this run.
std::optional<size_t> FacadeTrackRow(std::span<const size_t> run, const WindowMatchReport& report,
                                     std::span<const WindowPlacement> placements)
{
    std::vector<unsigned> support(report.exteriorRows.size());
    for (const auto index : run)
    {
        const auto& placement = placements[report.interiorOpenings[index].pieces.front()];
        if (placement.method == WindowPlacementMethod::Corner ||
            placement.method == WindowPlacementMethod::Stack)
        {
            return {};
        }
        if (placement.valid && placement.exteriorRow >= 0)
        {
            support[placement.exteriorRow] += placement.method == WindowPlacementMethod::Projection ? 1 : 3;
        }
    }
    const auto best = std::max_element(support.begin(), support.end());
    return best != support.end() && *best ? std::optional<size_t>(best - support.begin()) : std::nullopt;
}

// Confirm that independently fitted rows occupy the same wall indoors and outdoors.
bool StackedFacadeTracks(const FacadeTrack& a, const FacadeTrack& b, std::span<const WindowSurface> inside,
                         const WindowMatchReport& report)
{
    const auto& first = inside[a.sources.front()];
    const auto& second = inside[b.sources.front()];
    const Vec3 tangent{-first.normal.y, first.normal.x, 0};
    const float height = std::max(first.height, second.height);
    const auto gap = second.center - first.center;
    if (a.row == b.row || WindowDot(first.normal, second.normal) < .995f ||
        std::abs(WindowDot(gap, first.normal)) > .2f * height || std::abs(gap.z) < .65f * height ||
        std::abs(gap.z) > 3 * height ||
        WindowDot(inside[a.sources.back()].center - second.center, tangent) < -first.width ||
        WindowDot(inside[b.sources.back()].center - first.center, tangent) < -first.width)
    {
        return false;
    }
    const auto& wallA = report.exteriorRows[a.row];
    const auto& wallB = report.exteriorRows[b.row];
    return WindowDot(first.normal, wallA.normal) > .995f && WindowDot(wallA.normal, wallB.normal) > .995f &&
           std::abs(WindowDot(wallB.center - wallA.center, wallA.normal)) < .2f * height &&
           (wallB.center.z - wallA.center.z) * gap.z > 0;
}

// Score a common lateral translation, consuming bays in order on each exterior storey.
float FitFacadeTracks(std::span<const FacadeTrack> tracks, float shift, Vec3 tangent,
                      std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                      const WindowMatchReport& report, std::span<const WindowPlacement> placements,
                      const std::vector<bool>& occupied, std::vector<int>& matches)
{
    float score = 0;
    matches.clear();
    for (const auto& track : tracks)
    {
        const auto& row = report.exteriorRows[track.row];
        size_t next = 0;
        for (const auto index : track.sources)
        {
            const auto& source = inside[index];
            const float expected = WindowDot(source.center, tangent) + shift;
            float error = INFINITY;
            size_t best = row.openings.size();
            for (size_t j = next; j < row.openings.size(); ++j)
            {
                const auto target = row.openings[j];
                const auto& pane = outside[target];
                const float distance = std::abs(WindowDot(pane.center, tangent) - expected);
                const float width = std::max(source.width, pane.width);
                if (!occupied[target] && distance <= .7f * width &&
                    WindowShapeDifference(source, pane) < .9f &&
                    WindowDot(pane.normal, source.normal) > .995f && distance / width < error)
                {
                    error = distance / width;
                    best = j;
                }
            }
            if (best == row.openings.size())
            {
                score += 1.25f;
                matches.push_back(-1);
            }
            else
            {
                const auto target = row.openings[best];
                const auto& previous = placements[report.interiorOpenings[index].pieces.front()];
                const auto piece = report.exteriorOpenings[target].pieces.front();
                score += .42f * error;
                if (previous.matched && previous.exterior != static_cast<int>(piece))
                {
                    score += previous.method == WindowPlacementMethod::Projection ? .05f : .24f;
                }
                matches.push_back(static_cast<int>(target));
                next = best + 1;
            }
        }
    }
    return score;
}

// Correct inconsistent bay spacing only where two observed storeys can support one registration.
void RegisterFacadeTracks(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                          const WindowMatchReport& report, float scale, std::vector<WindowView>& views,
                          std::vector<WindowPlacement>& placements)
{
    std::vector<FacadeTrack> tracks;
    for (const auto run : FacadeRuns(report.interiorRows, inside))
    {
        if (run.size() >= 2)
        {
            if (const auto row = FacadeTrackRow(run, report, placements);
                row && report.exteriorRows[*row].openings.size() > run.size())
            {
                tracks.push_back({run, *row});
            }
        }
    }
    std::vector<bool> registered(tracks.size());
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        if (registered[i])
        {
            continue;
        }
        std::vector<FacadeTrack> group{tracks[i]};
        std::vector<size_t> members{i};
        for (size_t j = i + 1; j < tracks.size(); ++j)
        {
            if (!registered[j] &&
                std::all_of(group.begin(), group.end(), [&](const FacadeTrack& prior)
                            { return StackedFacadeTracks(prior, tracks[j], inside, report); }))
            {
                group.push_back(tracks[j]);
                members.push_back(j);
            }
        }
        if (group.size() < 2)
        {
            continue;
        }
        const auto normal = inside[group.front().sources.front()].normal;
        const Vec3 tangent{-normal.y, normal.x, 0};
        std::vector<bool> included(inside.size()), occupied(outside.size());
        bool distorted = false;
        for (const auto& track : group)
        {
            for (size_t j = 0; j < track.sources.size(); ++j)
            {
                const auto index = track.sources[j];
                included[index] = true;
                if (j > 0 && views[index].valid && views[track.sources[j - 1]].valid)
                {
                    const auto previous = track.sources[j - 1];
                    const float span = WindowDot(inside[index].center - inside[previous].center, tangent);
                    const float placed = WindowDot(views[index].center - views[previous].center, tangent);
                    distorted |= std::abs(placed - span) > .3f * std::max(span, inside[index].height);
                }
            }
        }
        if (!distorted)
        {
            continue;
        }
        for (size_t j = 0; j < views.size(); ++j)
        {
            if (!included[j] && views[j].target >= 0)
            {
                occupied[views[j].target] = true;
            }
        }
        std::vector<int> best, matches;
        float bestScore = INFINITY;
        for (const auto& track : group)
        {
            for (const auto index : track.sources)
            {
                for (const auto target : report.exteriorRows[track.row].openings)
                {
                    const float shift = WindowDot(outside[target].center - inside[index].center, tangent);
                    const float score = FitFacadeTracks(group, shift, tangent, inside, outside, report,
                                                        placements, occupied, matches);
                    if (score < bestScore)
                    {
                        best = matches;
                        bestScore = score;
                    }
                }
            }
        }
        // Leave sparse and ambiguous tracks to the existing ordered row fit.
        if (best.empty() || std::any_of(best.begin(), best.end(), [](int match) { return match < 0; }))
        {
            continue;
        }
        size_t match = 0;
        for (const auto& track : group)
        {
            for (const auto index : track.sources)
            {
                const auto target = best[match++];
                const auto& pane = outside[target];
                views[index] = {pane.center, pane.normal, scale * WindowOpeningScale(inside[index], pane),
                                target, true};
                StoreRefinedWindowView(index, views[index], report, placements);
            }
        }
        for (const auto member : members)
        {
            registered[member] = true;
        }
    }
}
} // namespace

// Keep the final bay order even if independent local matches found the right bays in reverse.
void OrderWindowFacades(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                        const WindowMatchReport& report, float scale,
                        std::vector<WindowPlacement>& placements, bool shareTrackCoordinates)
{
    auto views = CurrentWindowViews(report, placements);
    if (shareTrackCoordinates)
    {
        RegisterFacadeTracks(inside, outside, report, scale, views, placements);
    }
    for (const auto run : FacadeRuns(report.interiorRows, inside))
    {
        if (run.size() < 2)
        {
            continue;
        }
        const auto& first = inside[run.front()];
        const Vec3 tangent{-first.normal.y, first.normal.x, 0};
        const auto anchor = views[run.front()];
        std::vector<size_t> order;
        for (const auto index : run)
        {
            const auto& view = views[index];
            if (view.valid && WindowDot(view.normal, first.normal) > .97f &&
                std::abs(view.center.z - anchor.center.z) <= .6f * first.height)
            {
                order.push_back(index);
            }
        }
        const auto position = [&](size_t index)
        {
            const auto& placement = placements[report.interiorOpenings[index].pieces.front()];
            return WindowDot(views[index].center + placement.slotOffset, tangent);
        };
        auto sorted = order;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [&](size_t a, size_t b) { return position(a) < position(b); });
        if (sorted == order)
        {
            continue;
        }
        std::vector<WindowView> destinations;
        std::vector<Vec3> slots;
        for (const auto index : sorted)
        {
            destinations.push_back(views[index]);
            slots.push_back(placements[report.interiorOpenings[index].pieces.front()].slotOffset);
        }
        for (size_t j = 0; j < order.size(); ++j)
        {
            const auto index = order[j];
            auto view = destinations[j];
            if (view.target >= 0 && WindowDot(slots[j], slots[j]) < 1e-4f)
            {
                view.scale = scale * WindowOpeningScale(inside[index], outside[view.target]);
            }
            StoreRefinedWindowView(index, view, report, placements);
            for (const auto piece : report.interiorOpenings[index].pieces)
            {
                placements[piece].slotOffset = placements[piece].facadeOffset = slots[j];
            }
        }
    }
    // Some independently fitted rows already agree on a destination. Give
    // these the same treatment as a corner with only one measured bay.
    views = CurrentWindowViews(report, placements);
    for (const auto run : FacadeRuns(report.interiorRows, inside))
    {
        size_t first = 0;
        while (first < run.size())
        {
            const int target = views[run[first]].target;
            size_t end = first + 1;
            while (target >= 0 && end < run.size() && views[run[end]].target == target)
            {
                ++end;
            }
            if (end - first >= 2)
            {
                StoreSharedWindowSlots(run.subspan(first, end - first), target, outside, report, views,
                                       placements);
            }
            first = end;
        }
    }
}
} // namespace ws
