// Trace closed glass boundaries, fit sustained straight segments, and refill their enclosed regions.
#pragma once
#include "EdgeAperture.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace ws::aperture_contour
{
struct Point
{
    double x, y;
};

struct Segment
{
    unsigned first, last;
    Point start, end;
    bool fitted = false;
};

// Measure perpendicular distance to a candidate boundary segment.
inline double Distance(Point point, Point first, Point last)
{
    const double dx = last.x - first.x, dy = last.y - first.y;
    const double length = std::hypot(dx, dy);
    return length ? std::abs(dx * (first.y - point.y) - (first.x - point.x) * dy) / length
                  : std::hypot(point.x - first.x, point.y - first.y);
}

// Partition a boundary iteratively so noisy contours cannot exhaust the call stack.
inline std::vector<Segment> Partition(const std::vector<Point>& points)
{
    std::vector<std::pair<unsigned, unsigned>> pending{{0, unsigned(points.size() - 1)}};
    std::vector<Segment> segments;
    std::size_t examined = 0;
    while (!pending.empty())
    {
        const auto [first, last] = pending.back();
        pending.pop_back();
        double maximum = 0;
        unsigned split = first;
        for (unsigned sample = first + 1; sample < last; ++sample)
        {
            if (++examined > points.size() * 64)
            {
                // Dense artwork can contain pathological sawteeth. Keep it unchanged
                // when partitioning would exceed a linear work budget.
                return {{0, unsigned(points.size() - 1), points.front(), points.back()}};
            }
            const double distance = Distance(points[sample], points[first], points[last]);
            if (distance > maximum)
            {
                maximum = distance;
                split = sample;
            }
        }
        if (maximum > 3 && split > first && split < last)
        {
            pending.emplace_back(split, last);
            pending.emplace_back(first, split);
        }
        else
        {
            segments.push_back({first, last, points[first], points[last]});
        }
    }
    return segments;
}

// Fit a noisy straight run while retaining clean raster lines and unsupported curvature verbatim.
inline void FitSegment(Segment& segment, const std::vector<Point>& points)
{
    const Point first = points[segment.first], last = points[segment.last];
    const double dx = last.x - first.x, dy = last.y - first.y;
    if (std::hypot(dx, dy) < 20)
    {
        return;
    }
    const bool horizontal = std::abs(dx) >= std::abs(dy);
    const double count = segment.last - segment.first + 1;
    double alongMean = 0, acrossMean = 0;
    for (unsigned sample = segment.first; sample <= segment.last; ++sample)
    {
        alongMean += (horizontal ? points[sample].x : points[sample].y) / count;
        acrossMean += (horizontal ? points[sample].y : points[sample].x) / count;
    }
    double covariance = 0, variance = 0;
    for (unsigned sample = segment.first; sample <= segment.last; ++sample)
    {
        const double along = (horizontal ? points[sample].x : points[sample].y) - alongMean;
        const double across = (horizontal ? points[sample].y : points[sample].x) - acrossMean;
        covariance += along * across;
        variance += along * along;
    }
    const double slope = variance ? covariance / variance : 0;
    double squaredError = 0;
    unsigned supported = 0;
    double quarterErrors[4]{};
    unsigned quarterCounts[4]{};
    for (unsigned sample = segment.first; sample <= segment.last; ++sample)
    {
        const double along = horizontal ? points[sample].x : points[sample].y;
        const double across = horizontal ? points[sample].y : points[sample].x;
        const double residual = across - acrossMean - slope * (along - alongMean);
        squaredError += residual * residual / count;
        supported += std::abs(residual) <= 1.5;
        const unsigned quarter = std::min(3u, (sample - segment.first) * 4 / unsigned(count));
        quarterErrors[quarter] += residual;
        ++quarterCounts[quarter];
    }
    if (squaredError < 0.35 || supported < count * 0.8)
    {
        return;
    }
    for (unsigned quarter = 0; quarter < 4; ++quarter)
    {
        if (quarterCounts[quarter] && std::abs(quarterErrors[quarter] / quarterCounts[quarter]) > 0.25)
        {
            return;
        }
    }
    const double firstAlong = horizontal ? first.x : first.y, lastAlong = horizontal ? last.x : last.y;
    const double firstAcross = acrossMean + slope * (firstAlong - alongMean);
    const double lastAcross = acrossMean + slope * (lastAlong - alongMean);
    segment.start = horizontal ? Point{firstAlong, firstAcross} : Point{firstAcross, firstAlong};
    segment.end = horizontal ? Point{lastAlong, lastAcross} : Point{lastAcross, lastAlong};
    segment.fitted = true;
}

// Join adjacent fitted edges at their intersection to retain sharp polygon corners.
inline void JoinSegments(Segment& before, Segment& after)
{
    if (!before.fitted || !after.fitted)
    {
        return;
    }
    const Point a{before.end.x - before.start.x, before.end.y - before.start.y};
    const Point b{after.end.x - after.start.x, after.end.y - after.start.y};
    const double determinant = a.x * b.y - a.y * b.x;
    if (std::abs(determinant) < 0.001)
    {
        return;
    }
    const Point difference{after.start.x - before.start.x, after.start.y - before.start.y};
    const double position = (difference.x * b.y - difference.y * b.x) / determinant;
    const Point intersection{before.start.x + position * a.x, before.start.y + position * a.y};
    if (std::hypot(intersection.x - before.end.x, intersection.y - before.end.y) <= 4 &&
        std::hypot(intersection.x - after.start.x, intersection.y - after.start.y) <= 4)
    {
        before.end = after.start = intersection;
    }
}

// Preserve the full winding of each closed contour, replacing only accepted straight runs.
inline std::vector<Point> FitBoundary(const std::vector<Point>& boundary, bool& changed)
{
    auto segments = Partition(boundary);
    for (auto& segment : segments)
    {
        FitSegment(segment, boundary);
        changed = changed || segment.fitted;
    }
    for (unsigned index = 0; index < segments.size(); ++index)
    {
        JoinSegments(segments[index], segments[(index + 1) % segments.size()]);
    }
    std::vector<Point> polygon;
    for (const auto& segment : segments)
    {
        if (segment.fitted)
        {
            polygon.push_back(segment.start);
            polygon.push_back(segment.end);
        }
        else
        {
            polygon.insert(polygon.end(), boundary.begin() + segment.first,
                           boundary.begin() + segment.last + 1);
        }
    }
    return polygon;
}

// Extract directed pixel edges; right turns keep diagonally touching panes separate.
inline std::vector<std::vector<Point>> TraceBoundaries(const std::vector<std::uint8_t>& mask, unsigned width,
                                                       unsigned height)
{
    const unsigned stride = width + 1;
    std::vector<std::uint8_t> outgoing(std::size_t(stride) * (height + 1));
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const unsigned pixel = y * width + x;
            if (mask[pixel] < 128)
            {
                continue;
            }
            if (!y || mask[pixel - width] < 128)
            {
                outgoing[y * stride + x] |= 1;
            }
            if (x + 1 == width || mask[pixel + 1] < 128)
            {
                outgoing[y * stride + x + 1] |= 2;
            }
            if (y + 1 == height || mask[pixel + width] < 128)
            {
                outgoing[(y + 1) * stride + x + 1] |= 4;
            }
            if (!x || mask[pixel - 1] < 128)
            {
                outgoing[(y + 1) * stride + x] |= 8;
            }
        }
    }
    std::vector<std::vector<Point>> boundaries;
    const int directions[4]{1, int(stride), -1, -int(stride)};
    for (unsigned seed = 0; seed < outgoing.size(); ++seed)
    {
        while (outgoing[seed])
        {
            std::vector<Point> boundary;
            unsigned vertex = seed, direction = 0;
            while (!(outgoing[vertex] & (1u << direction)))
            {
                ++direction;
            }
            do
            {
                boundary.push_back({double(vertex % stride), double(vertex / stride)});
                outgoing[vertex] &= std::uint8_t(~(1u << direction));
                vertex = unsigned(int(vertex) + directions[direction]);
                const unsigned choices[]{(direction + 1) % 4, direction, (direction + 3) % 4};
                for (const unsigned next : choices)
                {
                    if (outgoing[vertex] & (1u << next))
                    {
                        direction = next;
                        break;
                    }
                }
            } while (vertex != seed);
            boundary.push_back(boundary.front());
            boundaries.push_back(std::move(boundary));
        }
    }
    return boundaries;
}
} // namespace ws::aperture_contour

namespace ws
{
// Fill fitted contours with even-odd winding, retaining holes, nested panes, and protected source strokes.
inline bool FitApertureContours(std::vector<std::uint8_t>& mask, unsigned width, unsigned height,
                                const std::vector<ApertureFeature>& features)
{
    if (!width || !height || mask.size() != std::size_t(width) * height || features.size() != mask.size())
    {
        return false;
    }
    auto boundaries = aperture_contour::TraceBoundaries(mask, width, height);
    bool fitted = false;
    std::vector<std::vector<double>> crossings(height);
    for (const auto& boundary : boundaries)
    {
        double area = 0;
        auto minimum = boundary.front(), maximum = boundary.front();
        for (unsigned index = 1; index < boundary.size(); ++index)
        {
            area += boundary[index - 1].x * boundary[index].y - boundary[index].x * boundary[index - 1].y;
            minimum.x = std::min(minimum.x, boundary[index].x);
            minimum.y = std::min(minimum.y, boundary[index].y);
            maximum.x = std::max(maximum.x, boundary[index].x);
            maximum.y = std::max(maximum.y, boundary[index].y);
        }
        // Opaque holes and small pane details retain their exact contour.
        const double boundsArea = (maximum.x - minimum.x) * (maximum.y - minimum.y);
        const bool straightSided = area >= boundsArea * 1.7;
        const auto polygon = straightSided && area > 128 && boundary.size() <= 65536
                                 ? aperture_contour::FitBoundary(boundary, fitted)
                                 : boundary;
        for (unsigned index = 0; index < polygon.size(); ++index)
        {
            const auto first = polygon[index], last = polygon[(index + 1) % polygon.size()];
            if (first.y == last.y)
            {
                continue;
            }
            const int top = std::max(0, int(std::ceil(std::min(first.y, last.y) - 0.5)));
            const int bottom = std::min(int(height), int(std::ceil(std::max(first.y, last.y) - 0.5)));
            for (int y = top; y < bottom; ++y)
            {
                crossings[y].push_back(first.x +
                                       (y + 0.5 - first.y) * (last.x - first.x) / (last.y - first.y));
            }
        }
    }
    if (!fitted)
    {
        return false;
    }
    std::vector<std::uint8_t> result(mask.size());
    for (unsigned y = 0; y < height; ++y)
    {
        auto& row = crossings[y];
        std::sort(row.begin(), row.end());
        for (unsigned edge = 0; edge + 1 < row.size(); edge += 2)
        {
            const int left = std::clamp(int(std::ceil(row[edge] - 0.5)), 0, int(width));
            const int right = std::clamp(int(std::ceil(row[edge + 1] - 0.5)), 0, int(width));
            std::fill(result.begin() + y * width + left, result.begin() + y * width + right, 255);
        }
    }
    for (unsigned pixel = 0; pixel < mask.size(); ++pixel)
    {
        if (mask[pixel] < 128 && result[pixel] >= 128 &&
            ((features[pixel].relief & 128) ||
             aperture_edges::ThinDivider(mask, width, height, pixel % width, pixel / width)))
        {
            result[pixel] = 0;
        }
    }
    if (result == mask)
    {
        return false;
    }
    mask = std::move(result);
    return true;
}
} // namespace ws
