// Recover enclosed pane regions from sustained material edges around independently classified glass seeds.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ws
{
// Store diffuse channels, seven-bit relief, and a high-bit protected stroke marker.
struct ApertureFeature
{
    std::uint8_t red, green, blue, relief;
    std::uint8_t normalX, normalY, normalVariance, hint;
    std::uint8_t glow, environment, material, colorVariance;
    std::uint8_t diffuseAlpha, normalAlpha, rawNormalX, rawNormalY;
};

namespace aperture_edges
{
struct Region
{
    unsigned left, right, top, bottom;
    std::vector<unsigned> pixels;
};

struct MaterialEdge
{
    int coordinate = 0;
    float score = 0;
    bool supported = false;
    bool reliefBoundary = false;
};

// Label glass with four-connectivity so diagonal contact cannot merge separate panes.
inline std::vector<Region> FindRegions(const std::vector<std::uint8_t>& mask, unsigned width, unsigned height)
{
    std::vector<Region> regions;
    std::vector<bool> visited(mask.size());
    for (unsigned seed = 0; seed < mask.size(); ++seed)
    {
        if (visited[seed] || mask[seed] < 128)
        {
            continue;
        }
        Region region{width, 0, height, 0, {seed}};
        visited[seed] = true;
        for (std::size_t head = 0; head < region.pixels.size(); ++head)
        {
            const unsigned pixel = region.pixels[head], x = pixel % width, y = pixel / width;
            region.left = std::min(region.left, x);
            region.right = std::max(region.right, x + 1);
            region.top = std::min(region.top, y);
            region.bottom = std::max(region.bottom, y + 1);
            const unsigned neighbors[]{x ? pixel - 1 : pixel, x + 1 < width ? pixel + 1 : pixel,
                                       y ? pixel - width : pixel, y + 1 < height ? pixel + width : pixel};
            for (const auto neighbor : neighbors)
            {
                if (!visited[neighbor] && mask[neighbor] >= 128)
                {
                    visited[neighbor] = true;
                    region.pixels.push_back(neighbor);
                }
            }
        }
        regions.push_back(std::move(region));
    }
    return regions;
}

// Read material evidence along either texture axis without crossing the image border.
inline std::array<float, 4> FeatureAt(const std::vector<ApertureFeature>& features, unsigned width,
                                      unsigned height, bool horizontal, int across, int along)
{
    const int x = horizontal ? along : across, y = horizontal ? across : along;
    const auto& value =
        features[std::clamp(y, 0, int(height) - 1) * width + std::clamp(x, 0, int(width) - 1)];
    return {value.red / 255.f, value.green / 255.f, value.blue / 255.f, (value.relief & 127) / 127.f};
}

// Leave already straight contours at their classified material boundary.
inline bool HasStraightContour(const Region& region, unsigned width, unsigned height)
{
    const unsigned paneWidth = region.right - region.left, paneHeight = region.bottom - region.top;
    std::vector<unsigned> rowLeft(paneHeight, width), rowRight(paneHeight);
    std::vector<unsigned> columnTop(paneWidth, height), columnBottom(paneWidth);
    for (const auto pixel : region.pixels)
    {
        const unsigned x = pixel % width, y = pixel / width;
        rowLeft[y - region.top] = std::min(rowLeft[y - region.top], x);
        rowRight[y - region.top] = std::max(rowRight[y - region.top], x);
        columnTop[x - region.left] = std::min(columnTop[x - region.left], y);
        columnBottom[x - region.left] = std::max(columnBottom[x - region.left], y);
    }
    const std::vector<unsigned>* edges[]{&rowLeft, &rowRight, &columnTop, &columnBottom};
    for (const auto* edge : edges)
    {
        std::vector<unsigned> counts(std::max(width, height) + 1);
        const unsigned first = unsigned(edge->size()) / 4, last = unsigned(edge->size()) * 3 / 4;
        unsigned prevailing = 0;
        for (unsigned sample = first; sample < last; ++sample)
        {
            prevailing = std::max(prevailing, ++counts[(*edge)[sample]]);
        }
        if (prevailing * 3 < (last - first) * 2)
        {
            return false;
        }
    }
    return true;
}

// Recognize a sustained sloping side so diagonal leading is not replaced with an axis-aligned fit.
inline bool HasSlopingSide(const Region& region, unsigned width)
{
    const unsigned rows = region.bottom - region.top;
    std::vector<unsigned> left(rows, width), right(rows);
    for (const auto pixel : region.pixels)
    {
        const unsigned x = pixel % width, y = pixel / width - region.top;
        left[y] = std::min(left[y], x);
        right[y] = std::max(right[y], x);
    }
    for (const auto* edge : {&left, &right})
    {
        const unsigned first = rows / 5, last = rows * 4 / 5;
        const double count = last - first, center = (first + last - 1) * 0.5;
        double mean = 0, covariance = 0, variance = 0;
        for (unsigned row = first; row < last; ++row)
        {
            mean += (*edge)[row] / count;
            covariance += (row - center) * (*edge)[row];
            variance += (row - center) * (row - center);
        }
        const double slope = variance ? covariance / variance : 0;
        double residual = 0;
        for (unsigned row = first; row < last; ++row)
        {
            const double error = (*edge)[row] - mean - slope * (row - center);
            residual += error * error / count;
        }
        if (std::abs(slope) * count > 4 && residual < 1)
        {
            return true;
        }
    }
    return false;
}

// Locate a persistent material transition, averaging along the edge rather than following grain texels.
inline MaterialEdge FindEdge(const std::vector<ApertureFeature>& features, unsigned width, unsigned height,
                             bool horizontal, int initial, int inward, int low, int high, int extent,
                             bool fixed = false)
{
    const int inset = (high - low) / 6;
    low += inset;
    high -= inset;
    const int radius = std::max(4, extent / 3);
    const int limit = int(horizontal ? height : width);
    MaterialEdge best;
    for (int edge = std::max(2, initial - (fixed ? 0 : radius));
         edge <= std::min(limit - 2, initial + (fixed ? 0 : radius)); ++edge)
    {
        std::array<float, 4> mean{};
        std::vector<std::array<float, 4>> differences;
        for (int along = low; along < high; ++along)
        {
            std::array<float, 4> difference{};
            for (int distance = 0; distance < 3; ++distance)
            {
                const auto inside = FeatureAt(features, width, height, horizontal,
                                              edge + inward * distance + (inward < 0 ? -1 : 0), along);
                const auto outside = FeatureAt(features, width, height, horizontal,
                                               edge - inward * (distance + 1) + (inward < 0 ? -1 : 0), along);
                for (unsigned channel = 0; channel < 4; ++channel)
                {
                    difference[channel] += (inside[channel] - outside[channel]) / 3;
                }
            }
            differences.push_back(difference);
            for (unsigned channel = 0; channel < 4; ++channel)
            {
                mean[channel] += difference[channel] / float(high - low);
            }
        }
        float strength = 0;
        for (unsigned channel = 0; channel < 4; ++channel)
        {
            strength += mean[channel] * mean[channel] * (channel == 3 ? 0.25f : 1.f);
        }
        strength = std::sqrt(strength);
        // A boundary must face the lit seed. The reverse step belongs to the
        // far side of a rail or the next pane and must never complete this one.
        const float inwardLight = mean[0] * 0.2126f + mean[1] * 0.7152f + mean[2] * 0.0722f;
        unsigned reliefSupport = 0;
        for (const auto& difference : differences)
        {
            reliefSupport += difference[3] < -0.06f;
        }
        const bool reliefBoundary = mean[3] < -0.12f && reliefSupport * 4 >= differences.size() * 3;
        if (strength < 0.025f || (inwardLight < 0.01f && !reliefBoundary))
        {
            continue;
        }
        unsigned supporting = 0;
        for (const auto& difference : differences)
        {
            float projection = 0;
            for (unsigned channel = 0; channel < 4; ++channel)
            {
                projection += difference[channel] * mean[channel] * (channel == 3 ? 0.25f : 1.f);
            }
            supporting += projection > strength * strength * 0.4f;
        }
        const bool supported = supporting * 4 >= differences.size() * 3;
        // Prefer the nearest equally strong transition; do not snap to a neighboring pane's frame.
        const float score = strength / (1 + 0.25f * std::abs(edge - initial) / radius);
        if (supported && (!best.supported || (reliefBoundary && !best.reliefBoundary) ||
                          (reliefBoundary == best.reliefBoundary && score > best.score)))
        {
            best = {edge, score, true, reliefBoundary};
        }
    }
    return best;
}

// Keep sustained source strokes while allowing short grain marks inside a verified physical enclosure.
inline bool LongSourceStroke(const std::vector<ApertureFeature>& features, unsigned width, unsigned height,
                             unsigned x, unsigned y)
{
    const int directions[8][2]{{1, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 1}, {-1, 2}, {-1, 1}, {-2, 1}};
    for (const auto& direction : directions)
    {
        const double scale = 1 / std::hypot(direction[0], direction[1]);
        unsigned supported = 0, missing = 0;
        for (int distance = -12; distance <= 12 && missing <= 5; ++distance)
        {
            const int px = int(x) + int(std::round(direction[0] * distance * scale));
            const int py = int(y) + int(std::round(direction[1] * distance * scale));
            if (px >= 0 && py >= 0 && px < int(width) && py < int(height) &&
                (features[py * width + px].relief & 128))
            {
                ++supported;
            }
            else
            {
                ++missing;
            }
        }
        if (supported >= 20)
        {
            return true;
        }
    }
    return false;
}

// Identify sustained thin dividers independently of the fitted outer contour.
inline bool ThinDivider(const std::vector<std::uint8_t>& mask, unsigned width, unsigned height, unsigned x,
                        unsigned y)
{
    const int axes[4][2]{{1, 0}, {0, 1}, {1, 1}, {1, -1}};
    for (const auto& axis : axes)
    {
        unsigned support = 0;
        for (int along = -2; along <= 2; ++along)
        {
            const int px = int(x) - axis[1] * along, py = int(y) + axis[0] * along;
            if (px < 2 || py < 2 || px + 2 >= int(width) || py + 2 >= int(height))
            {
                continue;
            }
            if (mask[py * width + px] >= 128)
            {
                continue;
            }
            bool before = false, after = false;
            for (int distance = 1; distance <= 2; ++distance)
            {
                before = before || mask[(py - axis[1] * distance) * width + px - axis[0] * distance] >= 128;
                after = after || mask[(py + axis[1] * distance) * width + px + axis[0] * distance] >= 128;
            }
            support += before && after;
        }
        if (support >= 4)
        {
            return true;
        }
    }
    return false;
}
} // namespace aperture_edges

// Avoid capturing extra source evidence for masks whose substantial contours are already clean lines.
inline bool NeedsApertureEdgeEvidence(const std::vector<std::uint8_t>& mask, unsigned width, unsigned height)
{
    if (!width || !height || mask.size() != std::size_t(width) * height)
    {
        return false;
    }
    for (const auto& region : aperture_edges::FindRegions(mask, width, height))
    {
        if (std::min(region.right - region.left, region.bottom - region.top) >= 16 &&
            !aperture_edges::HasStraightContour(region, width, height) &&
            !aperture_edges::HasSlopingSide(region, width))
        {
            return true;
        }
    }
    return false;
}

// Fit four independently supported source edges and fill their interior while retaining opaque inserts.
inline bool CompleteEdgeBoundedApertures(std::vector<std::uint8_t>& mask,
                                         const std::vector<ApertureFeature>& features, unsigned width,
                                         unsigned height)
{
    if (!width || !height || mask.size() != std::size_t(width) * height || features.size() != mask.size())
    {
        return false;
    }
    const auto original = mask;
    const auto regions = aperture_edges::FindRegions(original, width, height);
    std::vector<unsigned> owners(mask.size());
    for (unsigned regionIndex = 0; regionIndex < regions.size(); ++regionIndex)
    {
        if (regions[regionIndex].pixels.size() < 64)
        {
            continue;
        }
        for (const auto pixel : regions[regionIndex].pixels)
        {
            owners[pixel] = regionIndex + 1;
        }
    }
    for (const auto& region : regions)
    {
        const unsigned paneWidth = region.right - region.left, paneHeight = region.bottom - region.top;
        if (std::min(paneWidth, paneHeight) < 16 || region.pixels.size() * 5 < paneWidth * paneHeight * 4)
        {
            continue;
        }
        if (aperture_edges::HasStraightContour(region, width, height) ||
            aperture_edges::HasSlopingSide(region, width))
        {
            continue;
        }
        using aperture_edges::FindEdge;
        const auto left =
            FindEdge(features, width, height, false, region.left, 1, region.top, region.bottom, paneWidth);
        const auto right =
            FindEdge(features, width, height, false, region.right, -1, region.top, region.bottom, paneWidth);
        const auto top =
            FindEdge(features, width, height, true, region.top, 1, region.left, region.right, paneHeight);
        const auto bottom =
            FindEdge(features, width, height, true, region.bottom, -1, region.left, region.right, paneHeight);
        if (!left.supported || !right.supported || !top.supported || !bottom.supported ||
            left.coordinate >= right.coordinate || top.coordinate >= bottom.coordinate)
        {
            continue;
        }
        // Validate the completed enclosure, including newly recovered corners.
        // A straight fragment on an arch is insufficient support for a whole side.
        if (!FindEdge(features, width, height, false, left.coordinate, 1, top.coordinate, bottom.coordinate,
                      paneWidth, true)
                 .supported ||
            !FindEdge(features, width, height, false, right.coordinate, -1, top.coordinate, bottom.coordinate,
                      paneWidth, true)
                 .supported ||
            !FindEdge(features, width, height, true, top.coordinate, 1, left.coordinate, right.coordinate,
                      paneHeight, true)
                 .supported ||
            !FindEdge(features, width, height, true, bottom.coordinate, -1, left.coordinate, right.coordinate,
                      paneHeight, true)
                 .supported)
        {
            continue;
        }
        bool overlaps = false;
        const unsigned owner = owners[region.pixels.front()];
        for (int y = top.coordinate; y < bottom.coordinate && !overlaps; ++y)
        {
            for (int x = left.coordinate; x < right.coordinate; ++x)
            {
                const unsigned other = owners[y * width + x];
                if (other && other != owner)
                {
                    overlaps = true;
                    break;
                }
            }
        }
        if (overlaps)
        {
            continue;
        }
        unsigned contained = 0;
        for (const auto pixel : region.pixels)
        {
            const int x = pixel % width, y = pixel / width;
            contained +=
                x >= left.coordinate && x < right.coordinate && y >= top.coordinate && y < bottom.coordinate;
        }
        // A seed is independent glass evidence. Reject a model that cuts through it;
        // contour fitting handles small outward excursions separately.
        if (contained * 100 < region.pixels.size() * 98)
        {
            continue;
        }
        const int border = std::max(3, int(std::min(paneWidth, paneHeight)) / 4);
        const bool reliefEnclosure =
            left.reliefBoundary && right.reliefBoundary && top.reliefBoundary && bottom.reliefBoundary;
        for (int y = top.coordinate; y < bottom.coordinate; ++y)
        {
            for (int x = left.coordinate; x < right.coordinate; ++x)
            {
                const unsigned pixel = y * width + x;
                // Interior holes are material evidence, including nested panes and circular leading.
                const bool interior = x >= int(region.left) + border && x < int(region.right) - border &&
                                      y >= int(region.top) + border && y < int(region.bottom) - border;
                const auto& material = features[pixel];
                const bool darkMaterial =
                    material.red * 0.2126f + material.green * 0.7152f + material.blue * 0.0722f < 24;
                const bool protectedRelief = reliefEnclosure && (material.relief & 127) > 70;
                const bool protectedStroke =
                    (material.relief & 128) &&
                    (!reliefEnclosure || aperture_edges::LongSourceStroke(features, width, height, x, y));
                if (original[pixel] < 128 &&
                    (interior || (darkMaterial && !reliefEnclosure) || protectedRelief || protectedStroke ||
                     (!reliefEnclosure && aperture_edges::ThinDivider(original, width, height, x, y))))
                {
                    continue;
                }
                mask[pixel] = 255;
            }
        }
    }
    return mask != original;
}
} // namespace ws
