// Place the rendered opening on the solid exterior wall after correspondence is settled.
#pragma once
#include "windows/FacadeMapping.h"

namespace ws
{
struct FacadeTriangle
{
    Vec3 first, second, third, normal;
    Vec3 low, high;
};
using FacadeMeshes = std::span<const std::span<const FacadeTriangle>>;

// Retain upright triangles from visible parts of an opaque building mesh.
inline std::vector<FacadeTriangle> ReadFacadeTriangles(std::span<const Vec3> positions,
                                                       std::span<const std::uint16_t> indices,
                                                       std::span<const IndexRange> ranges,
                                                       std::span<const std::uint8_t> glass = {})
{
    std::vector<FacadeTriangle> walls;
    if (!glass.empty() && glass.size() != indices.size() / 3)
    {
        return walls;
    }
    for (const auto range : ranges)
    {
        if (range.first > indices.size() || range.count > indices.size() - range.first)
        {
            continue;
        }
        for (size_t i = range.first, end = i + range.count; i + 2 < end; i += 3)
        {
            if ((!glass.empty() && glass[i / 3]) ||
                std::max({indices[i], indices[i + 1], indices[i + 2]}) >= positions.size())
            {
                continue;
            }
            const auto a = positions[indices[i]], b = positions[indices[i + 1]],
                       c = positions[indices[i + 2]];
            const auto normal = WindowUnit(WindowCross(b - a, c - a));
            if (WindowDot(normal, normal) < .5f || std::abs(normal.z) > .5f)
            {
                continue;
            }
            walls.push_back(
                {a,
                 b,
                 c,
                 normal,
                 {std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})},
                 {std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})}});
        }
    }
    return walls;
}

// Clip a convex polygon against one side of the aperture's search volume.
inline size_t ClipFacadePolygon(std::span<const Vec3> polygon, std::span<Vec3> clipped, Vec3 axis,
                                float limit)
{
    size_t count = 0;
    auto previous = polygon.back();
    float previousDistance = WindowDot(previous, axis) - limit;
    for (const auto point : polygon)
    {
        const float distance = WindowDot(point, axis) - limit;
        if ((distance < 0 && previousDistance > 0) || (distance > 0 && previousDistance < 0))
        {
            const float t = previousDistance / (previousDistance - distance);
            const auto delta = point - previous;
            clipped[count++] = previous + Vec3{t * delta.x, t * delta.y, t * delta.z};
        }
        if (distance <= 0)
        {
            clipped[count++] = point;
        }
        previous = point;
        previousDistance = distance;
    }
    return count;
}

// Find the outermost part of the wall that overlaps the aperture.
inline std::optional<float> FacadeDepth(const FacadeTriangle& wall, Vec3 center, Vec3 tangent, Vec3 outward,
                                        float halfWidth, float halfHeight, float inwardLimit,
                                        float outwardLimit)
{
    const std::array<std::pair<Vec3, float>, 6> sides{{{tangent, halfWidth},
                                                       {{-tangent.x, -tangent.y, 0}, halfWidth},
                                                       {{0, 0, 1}, halfHeight},
                                                       {{0, 0, -1}, halfHeight},
                                                       {outward, outwardLimit},
                                                       {{-outward.x, -outward.y, 0}, inwardLimit}}};
    // Each of the six clipping planes can add at most one vertex to a triangle.
    std::array<std::array<Vec3, 9>, 2> polygon{};
    polygon[0] = {wall.first - center, wall.second - center, wall.third - center};
    size_t count = 3, buffer = 0;
    for (const auto& [axis, limit] : sides)
    {
        count = ClipFacadePolygon(std::span(polygon[buffer]).first(count), polygon[1 - buffer], axis, limit);
        if (!count)
        {
            return {};
        }
        buffer = 1 - buffer;
    }
    float front = -inwardLimit;
    for (const auto point : std::span(polygon[buffer]).first(count))
    {
        front = std::max(front, WindowDot(point, outward));
    }
    return front;
}

struct FacadeInterval
{
    float low{-INFINITY}, high{INFINITY};
};

inline constexpr float CurvedFacadeObstructionAlignment = .25f;

// Intersect a wall triangle with a horizontal line and return its lateral span.
inline std::optional<FacadeInterval> FacadeSlice(const FacadeTriangle& wall, Vec3 center, Vec3 tangent)
{
    const std::array points{wall.first - center, wall.second - center, wall.third - center};
    FacadeInterval span{INFINITY, -INFINITY};
    const auto include = [&](Vec3 point)
    {
        const float position = WindowDot(point, tangent);
        span.low = std::min(span.low, position);
        span.high = std::max(span.high, position);
    };
    for (size_t i = 0; i < points.size(); ++i)
    {
        const auto point = points[i], next = points[(i + 1) % points.size()];
        if (std::abs(point.z) < .01f)
        {
            include(point);
        }
        if ((point.z < 0 && next.z > 0) || (point.z > 0 && next.z < 0))
        {
            const float t = point.z / (point.z - next.z);
            const auto delta = next - point;
            include(point + Vec3{t * delta.x, t * delta.y, t * delta.z});
        }
    }
    return span.low <= span.high ? std::optional{span} : std::nullopt;
}

// Return center positions that fit the full pane width on one horizontal slice of a wall.
inline std::vector<FacadeInterval> SupportedFacadeSlice(std::span<const FacadeTriangle* const> nearby,
                                                        const FacadeTriangle& plane, Vec3 center,
                                                        Vec3 tangent, float halfWidth)
{
    std::vector<FacadeInterval> spans;
    for (const auto* wall : nearby)
    {
        if (wall->low.z > center.z + .01f || wall->high.z < center.z - .01f ||
            WindowDot(wall->normal, plane.normal) < .985f ||
            std::abs(WindowDot(wall->first - plane.first, plane.normal)) > 3 ||
            std::abs(WindowDot(wall->second - plane.first, plane.normal)) > 3 ||
            std::abs(WindowDot(wall->third - plane.first, plane.normal)) > 3)
        {
            continue;
        }
        if (const auto span = FacadeSlice(*wall, center, tangent))
        {
            spans.push_back(*span);
        }
    }
    std::sort(spans.begin(), spans.end(), [](const auto& a, const auto& b) { return a.low < b.low; });
    std::vector<FacadeInterval> centers;
    for (size_t i = 0; i < spans.size();)
    {
        auto span = spans[i++];
        // Adjacent triangles may differ by a small amount at a mesh seam.
        while (i < spans.size() && spans[i].low <= span.high + 1.f)
        {
            span.high = std::max(span.high, spans[i++].high);
        }
        if (span.high - span.low >= 2 * halfWidth)
        {
            centers.push_back({span.low + halfWidth, span.high - halfWidth});
        }
    }
    return centers;
}

// Find a center that fits the pane near its sill, center, and head on the same wall plane.
inline std::optional<Vec3> FitFacadePatch(std::span<const FacadeTriangle* const> nearby,
                                          const FacadeTriangle& plane, Vec3 center, Vec3 outward, float width,
                                          float height, FacadeInterval allowed)
{
    const Vec3 tangent{-outward.y, outward.x, 0};
    std::vector<FacadeInterval> centers{allowed};
    for (const float level : {-.49f, 0.f, .49f})
    {
        const Vec3 sample{center.x, center.y, center.z + level * height};
        const auto slices = SupportedFacadeSlice(nearby, plane, sample, tangent, .5f * width);
        std::vector<FacadeInterval> intersection;
        for (const auto a : centers)
        {
            for (const auto b : slices)
            {
                const FacadeInterval common{std::max(a.low, b.low), std::min(a.high, b.high)};
                if (common.low <= common.high)
                {
                    intersection.push_back(common);
                }
            }
        }
        centers = std::move(intersection);
        if (centers.empty())
        {
            return {};
        }
    }
    float shift = INFINITY;
    for (const auto span : centers)
    {
        const float candidate = std::clamp(0.f, span.low, span.high);
        if (std::abs(candidate) < std::abs(shift))
        {
            shift = candidate;
        }
    }
    auto point = center + Vec3{shift * tangent.x, shift * tangent.y, 0};
    const float depth = WindowDot(plane.first - point, plane.normal) / WindowDot(outward, plane.normal);
    return point + Vec3{depth * outward.x, depth * outward.y, 0};
}

// Find a broad, nearly parallel wall near an estimate; isolated ledges cannot anchor a pane.
inline std::optional<Vec3> NearestSupportedFacade(Vec3 center, Vec3 outward, float width, float height,
                                                  FacadeMeshes meshes, FacadeInterval allowed,
                                                  float maximumReach = INFINITY)
{
    struct Candidate
    {
        const FacadeTriangle* wall;
        float lowerBound;
    };
    const float reach = std::min(maximumReach, std::clamp(4 * std::max(width, height), 192.f, 768.f));
    std::vector<Candidate> candidates;
    std::vector<const FacadeTriangle*> nearby;
    for (const auto mesh : meshes)
    {
        for (const auto& wall : mesh)
        {
            // The supporting face must point out along the view.
            if (WindowDot(wall.normal, outward) < .965f)
            {
                continue;
            }
            const float x = center.x - std::clamp(center.x, wall.low.x, wall.high.x);
            const float y = center.y - std::clamp(center.y, wall.low.y, wall.high.y);
            const float z = center.z - std::clamp(center.z, wall.low.z, wall.high.z);
            const float cost = x * x + y * y + 4 * z * z;
            if (cost > reach * reach)
            {
                continue;
            }
            nearby.push_back(&wall);
            candidates.push_back({&wall, cost});
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.lowerBound < b.lowerBound; });
    std::optional<Vec3> nearest;
    float bestCost = reach * reach;
    struct Trial
    {
        const FacadeTriangle* wall;
        float elevation;
    };
    std::vector<Trial> tested;
    for (const auto candidate : candidates)
    {
        if (candidate.lowerBound > bestCost || tested.size() >= 32)
        {
            break;
        }
        const auto& wall = *candidate.wall;
        const float halfHeight = .5f * height;
        const float low = wall.low.z + halfHeight, high = wall.high.z - halfHeight;
        const float alternate = low <= high ? std::clamp(center.z, low, high) : center.z;
        for (const float elevation : {center.z, alternate})
        {
            if (std::any_of(tested.begin(), tested.end(),
                            [&](const Trial& trial)
                            {
                                return std::abs(trial.elevation - elevation) < 1.f &&
                                       WindowDot(trial.wall->normal, wall.normal) > .998f &&
                                       std::abs(WindowDot(wall.first - trial.wall->first,
                                                          trial.wall->normal)) < 2.f;
                            }))
            {
                continue;
            }
            tested.push_back({&wall, elevation});
            const auto point = FitFacadePatch(nearby, wall, {center.x, center.y, elevation}, outward, width,
                                              height, allowed);
            if (point)
            {
                const float dz = point->z - center.z;
                const float cost = Distance2(*point, center) + 3 * dz * dz;
                if (cost < bestCost)
                {
                    nearest = point;
                    bestCost = cost;
                }
            }
        }
    }
    return nearest;
}

// Clamp against the entire aperture footprint, including partial wall obstructions.
inline Vec3 WindowFacadeClearance(Vec3 center, Vec3 outward, float width, float height, FacadeMeshes meshes,
                                  float minimumAlignment = .75f, float maximumReach = INFINITY)
{
    const Vec3 tangent{-outward.y, outward.x, 0};
    const float halfWidth = .5f * width, halfHeight = .5f * height;
    const float limit = std::min(maximumReach, std::clamp(2 * std::max(width, height), 128.f, 384.f));
    const float reachX = limit * std::abs(outward.x) + halfWidth * std::abs(tangent.x);
    const float reachY = limit * std::abs(outward.y) + halfWidth * std::abs(tangent.y);
    std::optional<float> front;
    for (const auto mesh : meshes)
    {
        for (const auto& wall : mesh)
        {
            if (wall.high.x < center.x - reachX || wall.low.x > center.x + reachX ||
                wall.high.y < center.y - reachY || wall.low.y > center.y + reachY ||
                wall.high.z < center.z - halfHeight || wall.low.z > center.z + halfHeight ||
                std::abs(WindowDot(wall.normal, outward)) < minimumAlignment)
            {
                continue;
            }
            if (const auto depth =
                    FacadeDepth(wall, center, tangent, outward, halfWidth, halfHeight, 0, limit);
                depth && (!front || *depth > *front))
            {
                front = *depth;
            }
        }
    }
    if (front)
    {
        return {outward.x * *front, outward.y * *front, 0};
    }
    return {};
}

// Clear separate glazing and trim mounted directly in front of the mapped opening.
inline Vec3 WindowFacadeDetailOffset(Vec3 center, Vec3 outward, float width, float height,
                                     FacadeMeshes details)
{
    const float revealDepth = std::clamp(.5f * std::max(width, height), 24.f, 64.f);
    return WindowFacadeClearance(center, outward, width, height, details, .75f, revealDepth);
}

// Place estimates only on a supported wall; measured glass already provides its own footprint.
inline std::optional<Vec3> WindowFacadeOffset(Vec3 center, Vec3 outward, float width, float height,
                                              bool measured, FacadeMeshes meshes, FacadeMeshes preferred = {},
                                              FacadeInterval allowed = {})
{
    if (measured)
    {
        return WindowFacadeClearance(center, outward, width, height, meshes);
    }
    auto supported = NearestSupportedFacade(center, outward, width, height,
                                            preferred.empty() ? meshes : preferred, allowed);
    if (!supported && !preferred.empty())
    {
        supported = NearestSupportedFacade(center, outward, width, height, meshes, allowed);
    }
    if (!supported)
    {
        return {};
    }
    return *supported - center;
}

// Find the exterior wall at the center of a proposed bay, allowing for a faceted seam.
inline std::optional<float> CurvedFacadeDepth(Vec3 center, Vec3 outward, float reach, FacadeMeshes meshes)
{
    const Vec3 tangent{-outward.y, outward.x, 0};
    const float reachX = reach * std::abs(outward.x) + 1.f;
    const float reachY = reach * std::abs(outward.y) + 1.f;
    std::optional<float> nearest;
    for (const auto mesh : meshes)
    {
        for (const auto& wall : mesh)
        {
            if (wall.high.x < center.x - reachX || wall.low.x > center.x + reachX ||
                wall.high.y < center.y - reachY || wall.low.y > center.y + reachY ||
                wall.high.z < center.z - 1.f || wall.low.z > center.z + 1.f ||
                WindowDot(wall.normal, outward) < .9f)
            {
                continue;
            }
            const auto depth = FacadeDepth(wall, center, tangent, outward, 1.f, 1.f, reach, reach);
            if (depth && (!nearest || std::abs(*depth) < std::abs(*nearest)))
            {
                nearest = depth;
            }
        }
    }
    return nearest;
}

// Keep a missing bay on its curved facade while avoiding a projecting wall beside it.
inline std::optional<Vec3> FitCurvedFacadeBay(Vec3 center, Vec3 outward, float width, float height,
                                             FacadeMeshes walls, FacadeMeshes preferred,
                                             FacadeInterval allowed, std::optional<Vec3> fitted)
{
    const auto anchor = center + fitted.value_or(Vec3{});
    const auto clearanceAt = [&](Vec3 point, float span)
    {
        return WindowDot(WindowFacadeClearance(point, outward, span, height, walls,
                                               CurvedFacadeObstructionAlignment),
                         outward);
    };
    const float trimAllowance = .3f * width;
    const float clearance = clearanceAt(anchor, width);
    if (fitted && clearance <= trimAllowance)
    {
        return fitted;
    }

    const Vec3 tangent{-outward.y, outward.x, 0};
    if (fitted)
    {
        // A small shift along the wall can clear a pier without moving the view onto its front.
        const float initialShift = WindowDot(*fitted, tangent);
        for (int step = 1; step <= 8; ++step)
        {
            std::optional<Vec3> best;
            for (const float direction : {-1.f, 1.f})
            {
                const float shift = step * width * direction / 8;
                if (initialShift + shift < allowed.low || initialShift + shift > allowed.high)
                {
                    continue;
                }
                const auto seed = anchor + Vec3{shift * tangent.x, shift * tangent.y, 0};
                const auto depth =
                    CurvedFacadeDepth(seed, outward, trimAllowance, preferred.empty() ? walls : preferred);
                if (!depth)
                {
                    continue;
                }
                const auto candidate = seed + Vec3{*depth * outward.x, *depth * outward.y, 0};
                if (clearanceAt(candidate, width) <= trimAllowance &&
                    (!best || Distance2(candidate, center) < Distance2(*best, center)))
                {
                    best = candidate;
                }
            }
            if (best)
            {
                return *best - center;
            }
        }
    }

    // A convex or faceted projection can block the bay without offering a single flat patch.
    // Require structure in front of the center before moving the whole aperture outside it.
    if (clearanceAt(anchor, .2f * width) > trimAllowance)
    {
        return anchor - center + Vec3{clearance * outward.x, clearance * outward.y, 0};
    }
    return fitted;
}

// Keep grouped panes on the same wall, regardless of the solver that paired them.
inline void ClampWindowFacades(const WindowMatchReport& report, std::span<WindowPlacement> placements,
                               FacadeMeshes meshes, FacadeMeshes preferred = {}, FacadeMeshes details = {},
                               std::span<const std::uint32_t> attachedOwners = {})
{
    const auto views = CurrentWindowViews(report, placements);
    std::vector<Vec3> outward(views.size());
    std::vector<FacadeInterval> orderLimits(views.size());
    const auto origin = [&](size_t i)
    { return views[i].center + placements[report.interiorOpenings[i].pieces.front()].slotOffset; };
    for (const auto& row : report.interiorRows)
    {
        const Vec3 tangent{-row.normal.y, row.normal.x, 0};
        std::optional<size_t> previous;
        for (const auto index : row.openings)
        {
            if (!views[index].valid)
            {
                continue;
            }
            outward[index] = row.normal;
            if (previous)
            {
                const auto& source = report.interiorOpenings[index].surface;
                const auto delta = origin(index) - origin(*previous);
                const float gap = WindowDot(delta, tangent);
                if (gap >= 0 && std::abs(delta.z) <= .55f * source.height &&
                    std::abs(WindowDot(delta, row.normal)) <= .5f * source.height &&
                    WindowDot(views[index].normal, views[*previous].normal) > .97f)
                {
                    orderLimits[index].low = -.5f * gap;
                    orderLimits[*previous].high = .5f * gap;
                }
            }
            previous = index;
        }
    }
    for (size_t i = 0; i < views.size(); ++i)
    {
        const auto& view = views[i];
        if (!view.valid || view.scale <= 0)
        {
            continue;
        }
        const auto& opening = report.interiorOpenings[i];
        auto placement = placements[opening.pieces.front()];
        const float width = opening.surface.width / view.scale, height = opening.surface.height / view.scale;
        bool measured = view.target >= 0;
        if (measured && WindowDot(view.normal, report.exteriorOpenings[view.target].surface.normal) < .965f)
        {
            for (const auto piece : opening.pieces)
            {
                placements[piece].valid = false;
            }
            continue;
        }
        // A separately mounted window already locates the wall. The host mesh can also
        // contain a balcony railing well beyond it. Leave both the portal and its clip
        // depth at the mount for the local trim check in ClearWindowViews.
        if (measured && placement.exterior >= 0 &&
            static_cast<size_t>(placement.exterior) < attachedOwners.size() &&
            attachedOwners[placement.exterior])
        {
            continue;
        }
        if (placement.registeredFacade)
        {
            // The opening is interpolated on a measured facade. Keep its registration and clip forward trim.
            placement.facadeClearance =
                WindowDot(WindowFacadeClearance(origin(i), view.normal, width, height, meshes), view.normal);
            if (measured)
            {
                placement.facadeClearance =
                    std::max(placement.facadeClearance,
                             WindowDot(WindowFacadeDetailOffset(origin(i), view.normal, width, height, details),
                                       view.normal));
            }
            for (const auto piece : opening.pieces)
            {
                placements[piece] = placement;
            }
            continue;
        }
        auto portal = placement.portal;
        auto normal = view.normal;
        if (meshes.empty() && details.empty())
        {
            continue;
        }
        if (!measured && WindowDot(outward[i], outward[i]) > .5f)
        {
            // Two views of the same thin opening may already share its measured
            // exterior anchor. Keep them on that side of the facade.
            if (WindowDot(normal, outward[i]) < .97f)
            {
                const auto& surface = opening.surface;
                for (size_t j = 0; j < views.size(); ++j)
                {
                    const auto& other = views[j];
                    const auto& opposite = report.interiorOpenings[j].surface;
                    if (other.target >= 0 && Distance2(view.center, other.center) < 4 &&
                        WindowDot(view.normal, other.normal) > .995f &&
                        WindowDot(surface.normal, opposite.normal) < -.995f &&
                        Distance2(surface.center, opposite.center) < .25f * surface.width * surface.width)
                    {
                        measured = true;
                        break;
                    }
                }
            }
            if (!measured)
            {
                normal = outward[i];
                const auto& surface = opening.surface;
                portal = UprightWindowPortal(surface.center, view.center,
                                             {-surface.normal.x, -surface.normal.y, 0}, normal, view.scale);
            }
        }
        auto offset =
            WindowFacadeOffset(origin(i), normal, width, height, measured, meshes, preferred, orderLimits[i]);
        const bool estimatedCurve = !measured && placement.method == WindowPlacementMethod::Curve;
        if (estimatedCurve)
        {
            offset = FitCurvedFacadeBay(origin(i), normal, width, height, meshes, preferred, orderLimits[i],
                                        offset);
        }
        if (measured && offset)
        {
            *offset = *offset + WindowFacadeDetailOffset(origin(i) + *offset, normal, width, height, details);
        }
        if (offset)
        {
            placement.portal = portal;
        }
        else if (!measured)
        {
            // Only a back face near this anchor can contradict it. A wall across a courtyard cannot.
            const float reach = std::max(16.f, .5f * std::min(width, height));
            const Vec3 reverse{-normal.x, -normal.y, 0};
            if (WindowDot(normal, view.normal) < 0 ||
                NearestSupportedFacade(origin(i), reverse, width, height, meshes, {}, reach))
            {
                placement.valid = false;
            }
        }
        placement.facadeSupported = offset.has_value();
        placement.facadeOffset = placement.slotOffset + offset.value_or(Vec3{});
        const float obstructionAlignment = estimatedCurve ? CurvedFacadeObstructionAlignment : .75f;
        placement.facadeClearance =
            !measured && offset
                ? WindowDot(WindowFacadeClearance(origin(i) + *offset, normal, width, height, meshes,
                                                   obstructionAlignment),
                            normal)
                : 0;
        for (const auto piece : opening.pieces)
        {
            placements[piece] = placement;
        }
    }
}

// Translate the exterior anchor while preserving the assigned opening's yaw and scale.
inline Mat4 FacadeWindowPortal(const WindowPlacement& placement)
{
    auto portal = placement.portal;
    const auto offset = TransformDirection(portal, placement.facadeOffset);
    portal.m[0][3] -= offset.x;
    portal.m[1][3] -= offset.y;
    portal.m[2][3] -= offset.z;
    return portal;
}

// Reserve enough depth beyond the fitted portal to clip exterior glazing and its trim.
inline float ExteriorGlazingClearance(const WindowPlacement& placement, const Mat4& portal,
                                      Vec3 roomNormal, float frameDepth)
{
    constexpr float glazingMargin = 4.f;
    const float scale = std::sqrt(Distance2(TransformDirection(portal, {1, 0, 0}), {}));
    const float remainingDepth =
        frameDepth + WindowDot(roomNormal, TransformDirection(portal, placement.facadeOffset)) / scale;
    return std::max({0.f, remainingDepth, placement.facadeClearance}) + glazingMargin;
}
} // namespace ws
