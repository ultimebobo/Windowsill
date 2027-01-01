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

// Remove copies of surrounding buildings when their glazing is outside the linked shell.
void IgnoreExteriorSetDressing(const WindowPlacementInput& input, std::vector<std::uint8_t>& ignored)
{
    Mat4 toExterior{};
    if (!input.hostVolume.valid || input.insideSources.size() != input.inside.size() ||
        input.surroundingModels.empty() || !Inverse(input.doorPortal, toExterior))
    {
        return;
    }

    struct Reference
    {
        std::string_view model;
        std::vector<size_t> panes;
        bool reachesHost{};
    };
    std::map<std::uint32_t, Reference> references;
    const float scale = std::sqrt(Distance2(TransformDirection(toExterior, {1, 0, 0}), {}));
    for (size_t index = 0; index < input.inside.size(); ++index)
    {
        const auto& pane = input.inside[index];
        const auto& source = input.insideSources[index];
        if (!source.owner || !ValidWindowSurface(pane))
        {
            continue;
        }
        auto& reference = references[source.owner];
        reference.model = source.model;
        reference.panes.push_back(index);
        const float allowance = .2f * std::min(pane.width, pane.height) * scale;
        reference.reachesHost |=
            input.hostVolume.DistanceSquared(Transform(toExterior, pane.center)) <= allowance * allowance;
    }

    std::vector<const Reference*> scenery;
    std::string_view firstModel;
    bool multipleModels = false;
    unsigned localReferences = 0;
    for (const auto& [owner, reference] : references)
    {
        if (reference.reachesHost)
        {
            ++localReferences;
        }
        else if (!reference.model.empty() && std::ranges::contains(input.surroundingModels, reference.model))
        {
            multipleModels |= !firstModel.empty() && firstModel != reference.model;
            firstModel = reference.model;
            scenery.push_back(&reference);
        }
    }
    // A single reused model or one local pane does not establish a copied district.
    if (!multipleModels || localReferences < 2)
    {
        return;
    }
    ignored.resize(input.inside.size());
    for (const auto* reference : scenery)
    {
        for (const auto index : reference->panes)
        {
            ignored[index] = 1;
        }
    }
}

// Register nearby copies of glazing using the doorway pose and the spacing between openings.
void MatchAttachedGlazing(const WindowPlacementInput& input, const WindowMatchReport& report,
                          std::span<WindowPlacement> placements)
{
    Mat4 toExterior{};
    if (!input.entrance || input.insideSources.size() != input.inside.size() ||
        input.outsideSources.size() != input.outside.size() ||
        !std::ranges::any_of(input.outsideSources, &MappingSource::attached) ||
        !Inverse(input.doorPortal, toExterior))
    {
        return;
    }
    struct Choice
    {
        size_t index{SIZE_MAX};
        float distance{INFINITY};
        bool corroborated{}, unique{};

        // Keep only an unambiguous closest opening.
        void Consider(size_t candidate, float separation, bool supported)
        {
            if (supported != corroborated)
            {
                if (supported)
                {
                    *this = {candidate, separation, true, true};
                }
            }
            else if (separation < distance)
            {
                *this = {candidate, separation, supported, distance - separation > 1.f};
            }
            else if (separation - distance <= 1.f)
            {
                unique = false;
            }
        }
    };
    struct Candidate
    {
        size_t source, target;
        Vec3 offset;
    };
    std::vector<Candidate> candidates;
    for (size_t target = 0; target < report.exteriorOpenings.size(); ++target)
    {
        const auto& outside = report.exteriorOpenings[target];
        const auto& tag = input.outsideSources[outside.pieces.front()];
        if (!tag.attached || tag.model.empty() ||
            !std::ranges::all_of(outside.pieces, [&](size_t piece)
                                 { return input.outsideSources[piece].owner == tag.owner; }))
        {
            continue;
        }
        const auto& wall = outside.surface;
        const Vec3 tangent{-wall.normal.y, wall.normal.x, 0};
        for (size_t source = 0; source < report.interiorOpenings.size(); ++source)
        {
            const auto& inside = report.interiorOpenings[source];
            const auto& pane = inside.surface;
            const auto facing = WindowUnit(TransformDirection(toExterior, {-pane.normal.x, -pane.normal.y, 0}));
            if (input.insideSources[inside.pieces.front()].model != tag.model ||
                WindowDot(facing, wall.normal) < .965f || WindowShapeDifference(pane, wall) > .25f)
            {
                continue;
            }
            const auto offset = Transform(toExterior, pane.center) - wall.center;
            if (std::abs(offset.z) > .65f * wall.height ||
                std::abs(WindowDot(offset, tangent)) > 1.5f * wall.width ||
                std::abs(WindowDot(offset, wall.normal)) > wall.width)
            {
                continue;
            }
            candidates.push_back({source, target, offset});
        }
    }
    std::vector<Choice> nearestOutside(report.interiorOpenings.size());
    std::vector<Choice> nearestInside(report.exteriorOpenings.size());
    for (const auto& candidate : candidates)
    {
        const auto& wall = report.exteriorOpenings[candidate.target].surface;
        const bool supported = std::ranges::any_of(candidates, [&](const Candidate& other)
        {
            if (other.source == candidate.source || other.target == candidate.target)
            {
                return false;
            }
            const auto& neighbor = report.exteriorOpenings[other.target].surface;
            const auto span = neighbor.center - wall.center;
            const float width = std::min(wall.width, neighbor.width);
            const float tolerance = .3f * width;
            return WindowDot(wall.normal, neighbor.normal) >= .985f && std::abs(span.z) <= tolerance &&
                   std::abs(WindowDot(span, wall.normal)) <= tolerance &&
                   Distance2(wall.center, neighbor.center) >= width * width &&
                   Distance2(candidate.offset, other.offset) <= tolerance * tolerance;
        });
        const float distance = WindowDot(candidate.offset, candidate.offset);
        nearestOutside[candidate.source].Consider(candidate.target, distance, supported);
        nearestInside[candidate.target].Consider(candidate.source, distance, supported);
    }

    auto views = CurrentWindowViews(report, placements);
    for (size_t source = 0; source < nearestOutside.size(); ++source)
    {
        const auto candidate = nearestOutside[source];
        if (!candidate.unique || !nearestInside[candidate.index].unique ||
            nearestInside[candidate.index].index != source)
        {
            continue;
        }
        const auto& wall = report.exteriorOpenings[candidate.index].surface;
        const auto& pane = report.interiorOpenings[source].surface;
        for (size_t other = 0; other < views.size(); ++other)
        {
            if (other != source && views[other].target == static_cast<int>(candidate.index))
            {
                for (const auto piece : report.interiorOpenings[other].pieces)
                {
                    placements[piece].valid = false;
                }
            }
        }
        const WindowView view{wall.center, wall.normal, WindowOpeningScale(pane, wall),
                              static_cast<int>(candidate.index), true};
        StoreRefinedWindowView(source, view, report, placements, WindowPlacementMethod::Registration, true);
        views[source] = view;
    }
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

// Predict a nearby opening from a measured pane on the same interior wall.
std::optional<WindowView> NeighborWindowPrediction(size_t source, size_t anchor,
                                                  const WindowMatchReport& report,
                                                  std::span<const WindowPlacement> placements)
{
    const auto& pane = report.interiorOpenings[source].surface;
    const auto& reference = report.interiorOpenings[anchor].surface;
    const auto& placement = placements[report.interiorOpenings[anchor].pieces.front()];
    const float reach = std::max(reference.width, reference.height);
    const auto offset = pane.center - reference.center;
    Mat4 toExterior{};
    if (!placement.valid || !placement.matched || placement.registeredFacade ||
        placement.method == WindowPlacementMethod::Curve ||
        WindowDot(pane.normal, reference.normal) < .995f ||
        std::abs(WindowDot(offset, reference.normal)) > .1f * reach ||
        Distance2(pane.center, reference.center) > 4 * reach * reach ||
        !Inverse(placement.portal, toExterior))
    {
        return {};
    }
    const float scale = std::sqrt(Distance2(TransformDirection(placement.portal, {1, 0, 0}), {}));
    if (!std::isfinite(scale) || scale <= 0)
    {
        return {};
    }
    return WindowView{Transform(toExterior, pane.center),
                       WindowUnit(TransformDirection(toExterior, {-pane.normal.x, -pane.normal.y, 0})),
                       scale, -1, true};
}

// Allow modest reveal-depth differences while requiring a tight fit along the wall and in height.
bool FitsNeighborPrediction(const WindowSurface& pane, const WindowView& prediction,
                            const WindowSurface& target)
{
    const float width = pane.width / prediction.scale, height = pane.height / prediction.scale;
    const auto delta = target.center - prediction.center;
    const Vec3 tangent{-prediction.normal.y, prediction.normal.x, 0};
    return WindowDot(prediction.normal, target.normal) >= .995f &&
           std::abs(WindowDot(delta, prediction.normal)) <= .5f * std::max(width, height) &&
           std::abs(WindowDot(delta, tangent)) <= .25f * width && std::abs(delta.z) <= .1f * height &&
           std::abs(target.width - width) <= .1f * width && std::abs(target.height - height) <= .1f * height;
}

// Complete multipart glazing only when independent nearby measured panes agree on one unclaimed group.
void CompleteNeighborWindowPairs(const WindowMatchReport& report, std::span<WindowPlacement> placements)
{
    const auto views = CurrentWindowViews(report, placements);
    std::vector<size_t> claims(report.exteriorOpenings.size());
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            ++claims[view.target];
        }
    }
    std::vector<std::optional<size_t>> matches(views.size());
    std::vector<size_t> contenders(claims.size());
    for (size_t index = 0; index < views.size(); ++index)
    {
        const auto& opening = report.interiorOpenings[index];
        const auto& placement = placements[opening.pieces.front()];
        if (opening.pieces.size() < 2 || !views[index].valid || views[index].target >= 0 ||
            placement.registeredFacade || placement.method != WindowPlacementMethod::Neighborhood)
        {
            continue;
        }
        std::vector<size_t> support(claims.size());
        for (size_t anchor = 0; anchor < views.size(); ++anchor)
        {
            // Shared slots are one measurement and cannot supply independent anchors.
            if (views[anchor].target < 0 || claims[views[anchor].target] != 1)
            {
                continue;
            }
            const auto prediction = NeighborWindowPrediction(index, anchor, report, placements);
            if (!prediction)
            {
                continue;
            }
            std::optional<size_t> selected;
            size_t count = 0;
            for (size_t target = 0; target < claims.size(); ++target)
            {
                if (!claims[target] && report.exteriorOpenings[target].pieces.size() >= 2 &&
                    FitsNeighborPrediction(opening.surface, *prediction, report.exteriorOpenings[target].surface))
                {
                    selected = target;
                    ++count;
                }
            }
            if (count == 1)
            {
                ++support[*selected];
            }
        }
        size_t count = 0;
        for (size_t target = 0; target < support.size(); ++target)
        {
            if (support[target] >= 2)
            {
                matches[index] = target;
                ++count;
            }
        }
        if (count == 1)
        {
            ++contenders[*matches[index]];
        }
        else
        {
            matches[index].reset();
        }
    }
    for (size_t index = 0; index < matches.size(); ++index)
    {
        if (matches[index] && contenders[*matches[index]] == 1)
        {
            const size_t target = *matches[index];
            const auto& pane = report.interiorOpenings[index].surface;
            const auto& exterior = report.exteriorOpenings[target].surface;
            StoreRefinedWindowView(index, {exterior.center, exterior.normal, WindowOpeningScale(pane, exterior),
                                          static_cast<int>(target), true}, report, placements);
        }
    }
}

// Keep a projected ground-floor opening within the footprint of the entrance shell.
Vec3 ConfineToEntranceFootprint(Vec3 point, const HostVolume& host, const Mat4& boxToWorld)
{
    auto local = Transform(host.worldToBox, point);
    local.x = std::clamp(local.x, -1.f, 1.f);
    local.y = std::clamp(local.y, -1.f, 1.f);
    auto confined = Transform(boxToWorld, local);
    confined.z = point.z;
    return confined;
}

// Use glazing at the entrance elevation to recognize the ground floor and estimate the aperture scale.
void RepairDoorwayLevel(const WindowPlacementInput& input, const WindowMatchReport& report,
                        FacadeMeshes entranceWalls, std::span<WindowPlacement> placements)
{
    Mat4 toExterior{}, boxToWorld{};
    if (!input.entrance || !input.entranceVolume.valid || !input.entranceOwner ||
        input.outsideSources.size() != input.outside.size() ||
        !Inverse(input.doorPortal, toExterior) || !Inverse(input.entranceVolume.worldToBox, boxToWorld))
    {
        return;
    }
    const auto entrance = *input.entrance;
    const float geometryScale = std::sqrt(Distance2(TransformDirection(toExterior, {1, 0, 0}), {}));
    const auto atEntranceLevel = [&](const WindowSurface& pane)
    { return std::abs(pane.center.z - entrance.z) <= .55f * pane.height; };
    std::vector<size_t> groundGlazing;
    std::vector<float> ratios, sills;
    for (size_t index = 0; index < report.exteriorOpenings.size(); ++index)
    {
        const auto& opening = report.exteriorOpenings[index];
        if (!atEntranceLevel(opening.surface) ||
            !std::all_of(opening.pieces.begin(), opening.pieces.end(),
                         [&](size_t piece) { return input.outsideSources[piece].owner == input.entranceOwner; }))
        {
            continue;
        }
        groundGlazing.push_back(index);
        sills.push_back(opening.surface.center.z - .5f * opening.surface.height);
        for (const auto& interior : report.interiorOpenings)
        {
            auto source = interior.surface;
            source.center = Transform(toExterior, source.center);
            source.width *= geometryScale;
            source.height *= geometryScale;
            if (atEntranceLevel(source) && WindowShapeDifference(source, opening.surface) <= .2f)
            {
                ratios.push_back(1 / WindowOpeningScale(source, opening.surface));
            }
        }
    }
    if (groundGlazing.size() < 2 || ratios.empty())
    {
        return;
    }
    const float apertureScale = std::clamp(WindowMedian(std::move(ratios)), .5f, 1.5f);
    const float exteriorSill = WindowMedian(std::move(sills));
    const auto views = CurrentWindowViews(report, placements);
    std::vector<bool> occupied(report.exteriorOpenings.size());
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            occupied[view.target] = true;
        }
    }
    for (size_t index = 0; index < views.size(); ++index)
    {
        const auto& opening = report.interiorOpenings[index];
        const auto& pane = opening.surface;
        const auto& current = placements[opening.pieces.front()];
        auto source = pane;
        source.center = Transform(toExterior, pane.center);
        source.normal = WindowUnit(TransformDirection(toExterior, {-pane.normal.x, -pane.normal.y, 0}));
        source.width *= geometryScale;
        source.height *= geometryScale;
        if (!atEntranceLevel(source) || current.registeredFacade || current.method == WindowPlacementMethod::Curve)
        {
            continue;
        }
        const auto delta = source.center - entrance;
        const Vec3 seed = entrance + Vec3{delta.x * apertureScale, delta.y * apertureScale, delta.z * apertureScale};
        const float width = source.width * apertureScale, height = source.height * apertureScale;
        auto confined = ConfineToEntranceFootprint(seed, input.entranceVolume, boxToWorld);
        const Vec3 tangent{-source.normal.y, source.normal.x, 0};
        const auto& view = views[index];
        // A connected shell has its own measured ground-floor glazing. The entrance shell's
        // footprint must not pull an established opening back onto a different part of the building.
        if (view.target >= 0 && WindowDot(view.normal, source.normal) >= .965f)
        {
            const auto& target = report.exteriorOpenings[view.target];
            const bool belongsToConnectedShell = std::all_of(
                target.pieces.begin(), target.pieces.end(),
                [&](size_t piece) { return input.outsideSources[piece].owner != input.entranceOwner; });
            if (belongsToConnectedShell && atEntranceLevel(target.surface) &&
                WindowShapeDifference(source, target.surface) <= .2f)
            {
                continue;
            }
        }
        const bool groundedMatch = view.target >= 0 && WindowDot(view.normal, source.normal) >= .965f &&
            std::find(groundGlazing.begin(), groundGlazing.end(), static_cast<size_t>(view.target)) != groundGlazing.end();
        const bool pastSide = WindowDot(seed - confined, source.normal) > width ||
                              (groundedMatch && WindowDot(seed - view.center, source.normal) > 2 * height);
        if (groundedMatch && !pastSide)
        {
            continue;
        }
        // If the indoor wing extends past a side of the outdoor shell, use the nearest
        // opening on the return from the entrance as the anchor on that side.
        const Vec3 lateralAnchor = pastSide ? entrance : confined;
        size_t selected = report.exteriorOpenings.size();
        float bestCost = INFINITY;
        for (const auto targetIndex : groundGlazing)
        {
            const auto& target = report.exteriorOpenings[targetIndex].surface;
            if ((occupied[targetIndex] && static_cast<int>(targetIndex) != view.target) ||
                WindowDot(source.normal, target.normal) < .985f ||
                WindowShapeDifference(source, target) > .45f)
            {
                continue;
            }
            const auto shift = target.center - lateralAnchor;
            const float lateral = std::abs(WindowDot(shift, tangent));
            const float depth = std::abs(WindowDot(shift, source.normal));
            if (lateral > 2.5f * width || depth > 4 * height)
            {
                continue;
            }
            const float cost = lateral * lateral + .25f * depth * depth;
            if (cost < bestCost || (cost == bestCost && targetIndex < selected))
            {
                bestCost = cost;
                selected = targetIndex;
            }
        }
        if (selected < report.exteriorOpenings.size())
        {
            const auto& target = report.exteriorOpenings[selected].surface;
            occupied[selected] = true;
            StoreRefinedWindowView(index, {target.center, target.normal, WindowOpeningScale(pane, target),
                                          static_cast<int>(selected), true},
                                   report, placements, WindowPlacementMethod::Projection, true);
            continue;
        }
        if (groundedMatch)
        {
            continue;
        }

        // Transverse ground glazing marks the end of this facade. An estimate may
        // reach the corner without stretching onto a wall beyond that return.
        for (const auto targetIndex : groundGlazing)
        {
            const auto& target = report.exteriorOpenings[targetIndex].surface;
            const float across = WindowDot(target.normal, tangent);
            if (std::abs(across) < .97f || WindowDot(entrance - target.center, target.normal) > 0)
            {
                continue;
            }
            const float excess = WindowDot(confined - target.center, target.normal) + .5f * width;
            if (excess > 0)
            {
                confined = confined - Vec3{tangent.x * excess / across, tangent.y * excess / across, 0};
            }
        }
        // Near the door, start at its outdoor depth so a recessed indoor layout
        // does not send the view to an interior face behind the street wall.
        const float inset = WindowDot(entrance - confined, source.normal);
        if (inset > 0 && inset < 2 * height)
        {
            confined = confined + Vec3{source.normal.x * inset, source.normal.y * inset, 0};
        }
        // Keep a wall estimate in the lower part of the ground glazing band.
        confined.z = std::clamp(exteriorSill + .4f * height, seed.z - .4f * source.height, seed.z);
        // Leave a small margin for a reveal or leading around the fitted glass.
        if (const auto wall = NearestSupportedFacade(confined, source.normal, .8f * width, .8f * height,
                                                    entranceWalls, {});
            wall && std::abs(wall->z - source.center.z) <= .55f * source.height)
        {
            StoreRefinedWindowView(index, {*wall, source.normal, pane.height / height, -1, true},
                                   report, placements, WindowPlacementMethod::Projection, true);
        }
        else if (!view.valid || std::abs(view.center.z - source.center.z) > .85f * source.height)
        {
            for (const auto piece : opening.pieces)
            {
                placements[piece].valid = false;
            }
        }
    }
}

// Recover a rejected wall estimate on the outward side of the captured shell.
// The projected half extents bound every corner even when the box is oblique to the door.
void RecoverExteriorView(const WindowOpening& opening, const WindowPlacementInput& input,
                         std::span<WindowPlacement> placements)
{
    Mat4 boxToWorld{}, toExterior{};
    if (!input.hostVolume.valid || !Inverse(input.hostVolume.worldToBox, boxToWorld) ||
        !Inverse(input.doorPortal, toExterior))
    {
        return;
    }
    const auto& pane = opening.surface;
    const Vec3 outward{-pane.normal.x, -pane.normal.y, 0};
    const auto direction = WindowUnit(TransformDirection(toExterior, outward));
    const auto center = Transform(boxToWorld, {});
    const auto projected = Transform(toExterior, pane.center);
    const Vec3 tangent{-direction.y, direction.x, 0};
    const auto extent = [&](Vec3 axis)
    {
        float radius = 0;
        for (const Vec3 basis : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}})
        {
            radius += std::abs(WindowDot(axis, TransformDirection(boxToWorld, basis)));
        }
        return radius;
    };
    const float depth = extent(direction);
    const float span = extent(tangent);
    const float height = extent({0, 0, 1});
    if (std::min({depth, span, height}) <= 0)
    {
        return;
    }
    const float scale = std::max({std::sqrt(Distance2(TransformDirection(input.doorPortal, {1, 0, 0}), {})),
                                  pane.width / (2 * span), pane.height / (2 * height)});
    const float sideLimit = std::max(0.f, span - .5f * pane.width / scale);
    const float topLimit = std::max(0.f, height - .5f * pane.height / scale);
    const auto offset = projected - center;
    const float side = std::clamp(WindowDot(offset, tangent), -sideLimit, sideLimit);
    const auto target = center + Vec3{direction.x * depth + tangent.x * side,
                                      direction.y * depth + tangent.y * side,
                                      std::clamp(offset.z, -topLimit, topLimit)};
    WindowPlacement estimate;
    estimate.portal = UprightWindowPortal(pane.center, target, outward, direction, scale);
    estimate.valid = estimate.estimated = true;
    estimate.facadeSupported = false;
    estimate.method = WindowPlacementMethod::Entrance;
    for (const auto piece : opening.pieces)
    {
        placements[piece] = estimate;
    }
}

// Check the final aperture after slot sharing and facade offsets. Glass can be split
// across several meshes, including layers with the reverse winding.
void ClearWindowViews(const WindowPlacementInput& input, const WindowMatchReport& report,
                      FacadeMeshes walls, FacadeMeshes details, std::span<WindowPlacement> placements)
{
    for (const auto& opening : report.interiorOpenings)
    {
        const auto& placement = placements[opening.pieces.front()];
        if (!placement.valid)
        {
            RecoverExteriorView(opening, input, placements);
        }
        Mat4 inverse{};
        if (!placement.valid || !Inverse(FacadeWindowPortal(placement), inverse))
        {
            continue;
        }
        const auto& pane = opening.surface;
        const auto origin = Transform(inverse, pane.center);
        const auto normal = WindowUnit(TransformDirection(inverse, {-pane.normal.x, -pane.normal.y, 0}));
        const Vec3 tangent{-normal.y, normal.x, 0};
        const float scale = std::sqrt(Distance2(TransformDirection(inverse, {1, 0, 0}), {}));
        const float width = pane.width * scale, height = pane.height * scale;
        // Keep the search local to the reveal. Nearby buildings can also be detail candidates.
        const float reach = std::clamp(.75f * std::max(width, height), 32.f, 64.f);
        float clearance = placement.facadeClearance;
        for (const auto meshes : {walls, details})
        {
            const auto obstruction = WindowFacadeClearance(origin, normal, width, height, meshes,
                                                           CurvedFacadeObstructionAlignment, reach);
            clearance = std::max(clearance, WindowDot(obstruction, normal));
        }
        for (const auto& glass : input.outside)
        {
            const auto delta = glass.center - origin;
            const float facing = std::abs(WindowDot(normal, glass.normal));
            const float depth = WindowDot(normal, delta);
            if (facing < .75f || std::abs(depth) > reach ||
                std::abs(delta.z) >= .5f * (height + glass.height) ||
                std::abs(WindowDot(tangent, delta)) >= .5f * (width + facing * glass.width))
            {
                continue;
            }
            const float tilt = std::abs(WindowDot(tangent, glass.normal));
            const float edgeDepth = std::min(reach, depth + .5f * tilt * glass.width);
            clearance = std::max(clearance, edgeDepth + glass.frontDepth);
        }
        for (const auto piece : opening.pieces)
        {
            placements[piece].facadeClearance = clearance;
        }
    }
}
} // namespace

// Run the same complete placement pipeline for live geometry and numeric replays.
std::vector<WindowPlacement> PlaceWindows(const WindowPlacementInput& input, WindowMatchReport& report,
                                          FacadeMeshes walls, FacadeMeshes preferredWalls,
                                          FacadeMeshes facadeDetails, FacadeMeshes entranceWalls)
{
    std::vector<std::uint32_t> exteriorOwners, attachedOwners;
    if (input.outsideSources.size() == input.outside.size())
    {
        exteriorOwners.reserve(input.outsideSources.size());
        attachedOwners.reserve(input.outsideSources.size());
        for (const auto& source : input.outsideSources)
        {
            exteriorOwners.push_back(source.owner);
            attachedOwners.push_back(source.attached ? source.owner : 0);
        }
    }
    auto ignored = InteriorWindowOverlays(input.inside, input.insideSources);
    IgnoreExteriorSetDressing(input, ignored);
    auto placements = AlignWindows(input.inside, input.outside, input.doorPortal, input.hostVolume,
                                   input.entrance, &report, input.framedCircles, exteriorOwners, ignored,
                                   attachedOwners);
    CompleteWindowLightPairs(report, placements);
    CompleteEstimatedWindowPairs(report, placements);
    CompleteNeighborWindowPairs(report, placements);
    RegisterWindowLayout(report, placements, input.doorPortal);
    RepairDoorwayLevel(input, report, entranceWalls, placements);
    MatchAttachedGlazing(input, report, placements);
    ClampWindowFacades(report, placements, walls, preferredWalls, facadeDetails, attachedOwners);
    ClearWindowViews(input, report, walls, facadeDetails, placements);
    return placements;
}
} // namespace ws
