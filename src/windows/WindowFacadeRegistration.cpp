// Register complete measured window layouts when the doorway gives a misleading wall pose.
#include "windows/WindowFacadePlacement.h"

namespace ws
{
namespace
{
constexpr float maximumDimensionDifference = .35f;

struct WindowLayoutFit
{
    Mat4 rotation;
    Vec3 interiorCenter, exteriorCenter;
    float scale;
};

struct RegisteredLayout
{
    std::vector<size_t> targets;
    float cost{};
};

// Use the widest baseline to reduce the effect of small differences in the aperture centers.
std::pair<size_t, size_t> LayoutBaseline(std::span<const WindowOpening> openings)
{
    std::pair<size_t, size_t> baseline{};
    float longestSquared = 0;
    for (size_t first = 0; first < openings.size(); ++first)
    {
        for (size_t second = first + 1; second < openings.size(); ++second)
        {
            const float distance = Distance2(openings[first].surface.center, openings[second].surface.center);
            if (distance > longestSquared)
            {
                baseline = {first, second};
                longestSquared = distance;
            }
        }
    }
    return baseline;
}

// Project an interior opening into exterior space with its normal facing outdoors.
WindowSurface ProjectOpening(const WindowSurface& source, const WindowLayoutFit& fit)
{
    const auto offset = TransformDirection(fit.rotation, source.center - fit.interiorCenter);
    return {fit.exteriorCenter + Vec3{offset.x * fit.scale, offset.y * fit.scale, offset.z * fit.scale},
            TransformDirection(fit.rotation, {-source.normal.x, -source.normal.y, 0}),
            source.width * fit.scale, source.height * fit.scale};
}

// Test center position, signed facing, and aperture proportions under the shared transform.
float RegistrationError(const WindowSurface& projected, const WindowSurface& target)
{
    if (WindowDot(projected.normal, target.normal) < .985f)
    {
        return INFINITY;
    }
    const auto delta = target.center - projected.center;
    const Vec3 tangent{-target.normal.y, target.normal.x, 0};
    const float lateral = WindowDot(delta, tangent) / target.width;
    const float depth = WindowDot(delta, target.normal) / std::max(target.width, target.height);
    const float elevation = delta.z / target.height;
    if (std::abs(lateral) > .55f || std::abs(depth) > .55f || std::abs(elevation) > .5f)
    {
        return INFINITY;
    }
    const float width = std::log(target.width / projected.width);
    const float height = std::log(target.height / projected.height);
    if (std::max({std::abs(width), std::abs(height), std::abs(width - height)}) > maximumDimensionDifference)
    {
        return INFINITY;
    }
    return lateral * lateral + depth * depth + elevation * elevation + .25f * (width * width + height * height);
}

// Fit yaw from the window facing and scale from the separation of the two anchors.
std::optional<WindowLayoutFit> FitLayoutBaseline(const WindowSurface& first, const WindowSurface& second,
                                                 const WindowSurface& firstTarget, const WindowSurface& secondTarget)
{
    const auto offset = second.center - first.center;
    const auto distance = secondTarget.center - firstTarget.center;
    const Vec3 sourceOutward{-first.normal.x, -first.normal.y, 0};
    const auto rotation = UprightWindowPortal({}, {}, firstTarget.normal, sourceOutward, 1);
    const auto direction = TransformDirection(rotation, offset);
    const float scale = WindowDot(direction, distance) / WindowDot(direction, direction);
    if (scale <= 0)
    {
        return {};
    }
    const Vec3 interiorCenter{std::midpoint(first.center.x, second.center.x),
                              std::midpoint(first.center.y, second.center.y),
                              std::midpoint(first.center.z, second.center.z)};
    const Vec3 exteriorCenter{std::midpoint(firstTarget.center.x, secondTarget.center.x),
                              std::midpoint(firstTarget.center.y, secondTarget.center.y),
                              std::midpoint(firstTarget.center.z, secondTarget.center.z)};
    const WindowLayoutFit fit{rotation, interiorCenter, exteriorCenter, scale};
    if (!std::isfinite(RegistrationError(ProjectOpening(first, fit), firstTarget)) ||
        !std::isfinite(RegistrationError(ProjectOpening(second, fit), secondTarget)))
    {
        return {};
    }
    return fit;
}

// Require every opening to have a unique measured target under the same transform.
std::optional<RegisteredLayout> MeasureLayout(const WindowMatchReport& report, const WindowLayoutFit& fit)
{
    RegisteredLayout result;
    result.targets.reserve(report.interiorOpenings.size());
    std::vector<bool> claimed(report.exteriorOpenings.size());
    for (const auto& opening : report.interiorOpenings)
    {
        const auto projected = ProjectOpening(opening.surface, fit);
        size_t selected = report.exteriorOpenings.size();
        for (size_t index = 0; index < report.exteriorOpenings.size(); ++index)
        {
            const float error = RegistrationError(projected, report.exteriorOpenings[index].surface);
            if (std::isfinite(error))
            {
                if (selected < claimed.size() || claimed[index])
                {
                    return {};
                }
                selected = index;
                result.cost += error;
            }
        }
        if (selected == claimed.size())
        {
            return {};
        }
        claimed[selected] = true;
        result.targets.push_back(selected);
    }
    result.cost /= static_cast<float>(result.targets.size());
    return result;
}

// Retain measured doorway matches when an identical row could fit a farther facade.
bool PreservesEntranceMatches(const WindowMatchReport& report, std::span<const WindowPlacement> placements,
                              std::span<const size_t> targets)
{
    if (!report.entranceFit)
    {
        return true;
    }
    return std::all_of(report.entranceFit->openings.begin(), report.entranceFit->openings.end(),
                       [&](size_t index)
                       {
                           const auto& current = placements[report.interiorOpenings[index].pieces.front()];
                           const auto& pieces = report.exteriorOpenings[targets[index]].pieces;
                           return !current.matched ||
                                  std::find(pieces.begin(), pieces.end(), static_cast<size_t>(current.exterior)) !=
                                      pieces.end();
                       });
}

// Find a complete layout with independent support beyond its two fitted anchors.
std::optional<RegisteredLayout> FindMeasuredWindowLayout(const WindowMatchReport& report,
                                                         std::span<const WindowPlacement> placements,
                                                         const Mat4& doorPortal)
{
    const auto& inside = report.interiorOpenings;
    const auto& outside = report.exteriorOpenings;
    if (inside.size() < 3 || inside.size() > outside.size())
    {
        return {};
    }
    const auto [first, second] = LayoutBaseline(inside);
    if (first == second)
    {
        return {};
    }
    const auto& source = inside[first].surface;
    const auto& other = inside[second].surface;
    // A single row cannot establish which side of a building it belongs to.
    // Independent rows at different depths or elevations can expose a reversed load door.
    const bool singleRow = report.interiorRows.size() <= 1;
    std::vector<size_t> firstTargets, secondTargets;
    for (size_t index = 0; index < outside.size(); ++index)
    {
        const auto& target = outside[index].surface;
        // A repeated pattern on the far side can fit exactly after a half turn.
        // Compare in room space so rotated world and interior axes cancel out.
        const auto roomFacing = WindowUnit(TransformDirection(doorPortal, target.normal));
        if ((!singleRow || WindowDot(source.normal, roomFacing) < -.5f) &&
            WindowShapeDifference(source, target) <= maximumDimensionDifference)
        {
            firstTargets.push_back(index);
        }
        if ((!singleRow || WindowDot(other.normal, roomFacing) < -.5f) &&
            WindowShapeDifference(other, target) <= maximumDimensionDifference)
        {
            secondTargets.push_back(index);
        }
    }
    std::optional<RegisteredLayout> best;
    float alternative = INFINITY;
    for (const size_t firstTarget : firstTargets)
    {
        for (const size_t secondTarget : secondTargets)
        {
            if (firstTarget == secondTarget)
            {
                continue;
            }
            const auto fit = FitLayoutBaseline(source, other, outside[firstTarget].surface,
                                              outside[secondTarget].surface);
            if (!fit)
            {
                continue;
            }
            auto layout = MeasureLayout(report, *fit);
            if (!layout || layout->targets[first] != firstTarget || layout->targets[second] != secondTarget ||
                !PreservesEntranceMatches(report, placements, layout->targets))
            {
                continue;
            }
            if (!best || layout->cost < best->cost)
            {
                alternative = best ? best->cost : INFINITY;
                best = std::move(layout);
            }
            else
            {
                alternative = std::min(alternative, layout->cost);
            }
        }
    }
    if (best && alternative <= best->cost + .05f)
    {
        return {};
    }
    return best;
}

} // namespace

// Keep uniquely registered views centered on the measured glass while the renderer clips trim.
void RegisterWindowLayout(const WindowMatchReport& report, std::span<WindowPlacement> placements,
                          const Mat4& doorPortal)
{
    const auto layout = FindMeasuredWindowLayout(report, placements, doorPortal);
    if (!layout)
    {
        return;
    }
    const auto views = CurrentWindowViews(report, placements);
    const auto alreadyMatched = [](size_t target, const WindowView& view)
    { return view.valid && static_cast<int>(target) == view.target; };
    if (std::equal(layout->targets.begin(), layout->targets.end(), views.begin(), alreadyMatched))
    {
        return;
    }
    for (size_t index = 0; index < layout->targets.size(); ++index)
    {
        const size_t target = layout->targets[index];
        const auto& source = report.interiorOpenings[index].surface;
        const auto& exterior = report.exteriorOpenings[target].surface;
        const WindowView view{exterior.center, exterior.normal, WindowOpeningScale(source, exterior),
                              static_cast<int>(target), true};
        StoreRefinedWindowView(index, view, report, placements, WindowPlacementMethod::Registration, true);
    }
}
} // namespace ws
