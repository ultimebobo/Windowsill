// Extract window surfaces and map views through matched facade openings.
#pragma once
#include "core/PortalMath.h"
#include "geometry/GeometryRanges.h"
#include "config/Aperture.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <span>
#include <vector>

namespace ws
{
struct WindowSurface
{
    Vec3 center{}, normal{};
    float width{}, height{}, radius{};
    std::vector<IndexRange> ranges;
    float frontDepth{};
    bool estimatedAperture{};
};
// Project a vector onto an axis.
inline float WindowDot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
// Return a vector perpendicular to both inputs.
inline Vec3 WindowCross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
// Normalize a valid direction, or return zero for degenerate input.
inline Vec3 WindowUnit(Vec3 v)
{
    const float length = std::sqrt(WindowDot(v, v));
    return length > 1e-6f && std::isfinite(length) ? Vec3{v.x / length, v.y / length, v.z / length} : Vec3{};
}
// Crop the exterior culling projection to the current window rectangle.
inline Mat4 CropWindowClip(const Mat4& clip, float left, float bottom, float right, float top)
{
    if (right <= left || top <= bottom)
    {
        return clip;
    }
    auto crop = Mat4::Identity();
    crop.m[0][0] = 2 / (right - left);
    crop.m[0][3] = -(right + left) / (right - left);
    crop.m[1][1] = 2 / (top - bottom);
    crop.m[1][3] = -(top + bottom) / (top - bottom);
    return crop * clip;
}
// Decode a packed half-precision texture coordinate.
inline float WindowUVHalf(std::uint16_t bits)
{
    const unsigned exponent = (bits >> 10) & 31, fraction = bits & 1023;
    if (exponent == 31)
    {
        return std::numeric_limits<float>::quiet_NaN();
    }
    const float value =
        std::ldexp(float(exponent ? 1024 + fraction : fraction), exponent ? int(exponent) - 25 : -24);
    return bits & 32768 ? -value : value;
}
// Select triangles whose UVs cover the verified glass mask.
template <class Contains>
std::vector<std::uint8_t> WindowGlassTriangles(std::span<const UVPoint> uv,
                                               std::span<const std::uint16_t> indices, Contains contains)
{
    std::vector<std::uint8_t> glass(indices.size() / 3);
    for (size_t t = 0; t < glass.size(); ++t)
    {
        const unsigned a = indices[t * 3], b = indices[t * 3 + 1], c = indices[t * 3 + 2];
        if (std::max({a, b, c}) >= uv.size())
        {
            continue;
        }
        unsigned covered = 0, samples = 0;
        // Sample the triangle interior, not its corners: frame UVs often share
        // glass boundaries, and an arch can have its centroid on the leading.
        for (unsigned y = 0; y < 7; ++y)
        {
            for (unsigned x = 0; x < 7 - y; ++x)
            {
                const float u = (x + 1.f / 3) / 7, v = (y + 1.f / 3) / 7;
                const float s = uv[a].x * (1 - u - v) + uv[b].x * u + uv[c].x * v;
                const float t = uv[a].y * (1 - u - v) + uv[b].y * u + uv[c].y * v;
                covered += std::isfinite(s) && std::isfinite(t) && contains(s, t);
                ++samples;
            }
        }
        glass[t] = covered * 10 >= samples;
    }
    return glass;
}
// A window material can contain several disconnected openings or span several
// walls. Weld UV seams, then join only edge-connected, coplanar triangles.
inline std::vector<WindowSurface> SplitWindowSurfaces(std::span<const Vec3> vertices,
                                                      std::span<const std::uint16_t> indices,
                                                      std::span<const IndexRange> ranges,
                                                      std::span<const std::uint8_t> glass = {},
                                                      bool framing = false)
{
    struct Triangle
    {
        unsigned first, parent;
        Vec3 normal;
    };
    std::vector<Triangle> triangles;
    // Mask-confirmed glass can follow a slightly warped facade. Unclassified
    // geometry retains the strict limit used to reject trim and roof faces.
    const bool materialConfirmed = !glass.empty();
    const float maximumTilt = framing || materialConfirmed ? .1f : .02f;
    const float minimumAlignment = framing || materialConfirmed ? .996f : .999f;
    std::vector<unsigned> welded;
    std::map<std::array<std::int64_t, 3>, unsigned> positions;
    for (const auto p : vertices)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) > 1e8f)
        {
            return {};
        }
        const std::array<std::int64_t, 3> key{std::llround(p.x * 8), std::llround(p.y * 8),
                                              std::llround(p.z * 8)};
        auto [it, inserted] = positions.emplace(key, static_cast<unsigned>(positions.size()));
        welded.push_back(it->second);
    }
    std::map<std::pair<unsigned, unsigned>, std::vector<unsigned>> edges;
    const auto root = [&](unsigned i)
    {
        while (triangles[i].parent != i)
        {
            i = triangles[i].parent;
        }
        return i;
    };
    for (const auto range : ranges)
    {
        if (range.first > indices.size() || range.count > indices.size() - range.first || range.count % 3)
        {
            return {};
        }
        for (unsigned first = range.first; first < range.first + range.count; first += 3)
        {
            if (!glass.empty() && (first / 3 >= glass.size() || !glass[first / 3]))
            {
                continue;
            }
            unsigned v[3]{indices[first], indices[first + 1], indices[first + 2]};
            if (std::max({v[0], v[1], v[2]}) >= vertices.size())
            {
                return {};
            }
            const auto normal =
                WindowUnit(WindowCross(vertices[v[1]] - vertices[v[0]], vertices[v[2]] - vertices[v[0]]));
            // Upright facade windows only. Horizontal trim/roof surfaces must
            // not become extra windows or connect openings around a corner.
            // Low-poly framing and mask-confirmed panes can be slightly warped.
            if (WindowDot(normal, normal) < .9f || std::abs(normal.z) > maximumTilt)
            {
                continue;
            }
            const auto id = static_cast<unsigned>(triangles.size());
            triangles.push_back({first, id, normal});
            for (unsigned e = 0; e < 3; ++e)
            {
                const auto edge = std::minmax(welded[v[e]], welded[v[(e + 1) % 3]]);
                auto& neighbors = edges[{edge.first, edge.second}];
                for (const auto other : neighbors)
                {
                    if (std::abs(WindowDot(normal, triangles[other].normal)) > minimumAlignment)
                    {
                        triangles[root(id)].parent = root(other);
                    }
                }
                neighbors.push_back(id);
            }
        }
    }
    std::map<unsigned, std::vector<unsigned>> groups;
    for (unsigned i = 0; i < triangles.size(); ++i)
    {
        groups[root(i)].push_back(i);
    }
    std::vector<WindowSurface> result;
    for (const auto& [_, group] : groups)
    {
        WindowSurface surface;
        surface.normal =
            WindowUnit({triangles[group.front()].normal.x, triangles[group.front()].normal.y, 0});
        const Vec3 right{-surface.normal.y, surface.normal.x, 0};
        float low = std::numeric_limits<float>::infinity(), high = -low, bottom = low, top = -low;
        double planeSum = 0;
        for (const auto t : group)
        {
            const auto first = triangles[t].first;
            if (!surface.ranges.empty() && surface.ranges.back().first + surface.ranges.back().count == first)
            {
                surface.ranges.back().count += 3;
            }
            else
            {
                surface.ranges.push_back({first, 3});
            }
            for (unsigned v = 0; v < 3; ++v)
            {
                const auto p = vertices[indices[first + v]];
                const float horizontal = WindowDot(p, right);
                low = std::min(low, horizontal);
                high = std::max(high, horizontal);
                bottom = std::min(bottom, p.z);
                top = std::max(top, p.z);
                planeSum += WindowDot(p, surface.normal);
            }
        }
        surface.width = high - low;
        surface.height = top - bottom;
        if (surface.width < 8 || surface.height < 8)
        {
            continue;
        }
        const float middle = (low + high) * .5f;
        const float plane = static_cast<float>(planeSum / (3 * group.size()));
        surface.center = {right.x * middle + surface.normal.x * plane,
                          right.y * middle + surface.normal.y * plane, (bottom + top) * .5f};
        surface.radius = .5f * std::hypot(surface.width, surface.height);
        for (const auto t : group)
        {
            for (unsigned v = 0; v < 3; ++v)
            {
                const auto vertex = vertices[indices[triangles[t].first + v]];
                surface.radius = std::max(surface.radius, std::sqrt(Distance2(surface.center, vertex)));
                surface.frontDepth = std::max(surface.frontDepth,
                                              std::abs(WindowDot(vertex - surface.center, surface.normal)));
            }
        }
        result.push_back(std::move(surface));
    }
    return result;
}
// Measure the front of the overlapping glazing and trim in the same window mesh.
inline float WindowFrontDepth(const WindowSurface& glass, std::span<const WindowSurface> layers)
{
    constexpr float maximumLayerDepth = 64.f;
    const Vec3 right{-glass.normal.y, glass.normal.x, 0};
    float depth = glass.frontDepth;
    for (const auto& layer : layers)
    {
        const auto offset = layer.center - glass.center;
        const float front = WindowDot(offset, glass.normal) + layer.frontDepth;
        if (front > depth && front <= maximumLayerDepth &&
            std::abs(WindowDot(glass.normal, layer.normal)) >= .996f &&
            std::abs(WindowDot(offset, right)) < .5f * (glass.width + layer.width) &&
            std::abs(offset.z) < .5f * (glass.height + layer.height))
        {
            depth = front;
        }
    }
    return depth;
}

// Build a room-space plane that keeps scenery beyond the outer window face.
inline std::array<float, 4> WindowExteriorClipPlane(const Mat4& portal, Vec3 paneCenter, Vec3 roomNormal,
                                                    float exteriorClearance)
{
    const float scale = std::sqrt(Distance2(TransformDirection(portal, {1, 0, 0}), {}));
    const auto inward = WindowUnit(roomNormal);
    return {-inward.x, -inward.y, -inward.z, WindowDot(inward, paneCenter) - scale * exteriorClearance};
}

// Align the exterior opening to the interior center, facing, and scale.
inline Mat4 UprightWindowPortal(Vec3 inside, Vec3 outside, Vec3 insideNormal, Vec3 outsideNormal, float scale)
{
    const float angle =
        std::atan2(insideNormal.y, insideNormal.x) - std::atan2(outsideNormal.y, outsideNormal.x);
    Mat4 portal = Mat4::Identity();
    portal.m[0][0] = portal.m[1][1] = std::cos(angle) * scale;
    portal.m[0][1] = -std::sin(angle) * scale;
    portal.m[1][0] = std::sin(angle) * scale;
    portal.m[2][2] = scale;
    const auto offset = inside - Transform(portal, outside);
    portal.m[0][3] = offset.x;
    portal.m[1][3] = offset.y;
    portal.m[2][3] = offset.z;
    return portal;
}
// Legacy geometric helper when only an entrance orientation is available.
// Facade correspondence below resolves both outward directions explicitly.
inline Mat4 WindowPortal(const WindowSurface& inside, const WindowSurface& outside, const Mat4& doorPortal,
                         float scale)
{
    const auto expected = WindowUnit(TransformDirection(doorPortal, outside.normal));
    auto normal = inside.normal;
    if (WindowDot(expected, normal) < 0)
    {
        normal = {-normal.x, -normal.y, 0};
    }
    return UprightWindowPortal(inside.center, outside.center, normal, outside.normal, scale);
}
} // namespace ws
