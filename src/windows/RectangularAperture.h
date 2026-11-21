// Regularize repeated, nearly square pane contours without changing curved glass or interior leading.
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace ws
{
namespace aperture_detail
{
struct RectangularPane
{
    unsigned left, right, top, bottom;
    std::vector<unsigned> pixels, leftEdges, rightEdges, topEdges, bottomEdges;
};

// Read a robust contour coordinate from an already sorted collection of edge samples.
inline unsigned EdgeQuantile(const std::vector<unsigned>& samples, unsigned percentile)
{
    return samples[(samples.size() - 1) * percentile / 100];
}

// Find the prevailing straight edge across aligned panes, ignoring isolated contour excursions.
inline unsigned PrevailingEdge(const std::vector<unsigned>& samples, unsigned extent)
{
    std::vector<unsigned> counts(extent);
    for (const auto sample : samples)
    {
        ++counts[sample];
    }
    return static_cast<unsigned>(std::max_element(counts.begin(), counts.end()) - counts.begin());
}

// Extract glass components and retain only sufficiently large, straight, nearly square regions.
inline std::vector<RectangularPane> FindRectangularPanes(const std::vector<std::uint8_t>& mask,
                                                        unsigned width, unsigned height)
{
    std::vector<RectangularPane> panes;
    std::vector<bool> visited(mask.size());
    std::vector<unsigned> queue;
    for (unsigned seed = 0; seed < mask.size(); ++seed)
    {
        if (visited[seed] || mask[seed] < 128)
        {
            continue;
        }
        queue.clear();
        queue.push_back(seed);
        visited[seed] = true;
        RectangularPane pane{width, 0, height, 0};
        for (std::size_t head = 0; head < queue.size(); ++head)
        {
            const unsigned pixel = queue[head], x = pixel % width, y = pixel / width;
            pane.left = std::min(pane.left, x);
            pane.right = std::max(pane.right, x);
            pane.top = std::min(pane.top, y);
            pane.bottom = std::max(pane.bottom, y);
            const unsigned neighbors[]{x ? pixel - 1 : pixel, x + 1 < width ? pixel + 1 : pixel,
                                       y ? pixel - width : pixel, y + 1 < height ? pixel + width : pixel};
            for (const auto neighbor : neighbors)
            {
                if (!visited[neighbor] && mask[neighbor] >= 128)
                {
                    visited[neighbor] = true;
                    queue.push_back(neighbor);
                }
            }
        }
        const unsigned paneWidth = pane.right - pane.left + 1;
        const unsigned paneHeight = pane.bottom - pane.top + 1;
        if (std::min(paneWidth, paneHeight) < 48 || paneWidth * 3 < paneHeight * 2 ||
            paneHeight * 3 < paneWidth * 2 || queue.size() * 5 < paneWidth * paneHeight * 4)
        {
            continue;
        }
        std::vector<unsigned> rowLeft(paneHeight, width), rowRight(paneHeight);
        std::vector<unsigned> columnTop(paneWidth, height), columnBottom(paneWidth);
        for (const auto pixel : queue)
        {
            const unsigned x = pixel % width, y = pixel / width;
            rowLeft[y - pane.top] = std::min(rowLeft[y - pane.top], x);
            rowRight[y - pane.top] = std::max(rowRight[y - pane.top], x);
            columnTop[x - pane.left] = std::min(columnTop[x - pane.left], y);
            columnBottom[x - pane.left] = std::max(columnBottom[x - pane.left], y);
        }
        for (unsigned row = paneHeight / 4; row < paneHeight * 3 / 4; ++row)
        {
            pane.leftEdges.push_back(rowLeft[row]);
            pane.rightEdges.push_back(rowRight[row]);
        }
        for (unsigned column = paneWidth / 5; column < paneWidth * 4 / 5; ++column)
        {
            pane.topEdges.push_back(columnTop[column]);
            pane.bottomEdges.push_back(columnBottom[column]);
        }
        std::sort(pane.topEdges.begin(), pane.topEdges.end());
        std::sort(pane.bottomEdges.begin(), pane.bottomEdges.end());
        const unsigned straightTolerance = std::max(6u, paneHeight / 16);
        if (EdgeQuantile(pane.topEdges, 90) - EdgeQuantile(pane.topEdges, 10) > straightTolerance ||
            EdgeQuantile(pane.bottomEdges, 90) - EdgeQuantile(pane.bottomEdges, 10) > straightTolerance)
        {
            continue;
        }
        pane.pixels = queue;
        panes.push_back(std::move(pane));
    }
    return panes;
}
} // namespace aperture_detail

// Fit consistent contours only where independently detected panes form a repeated rectangular column.
inline bool RegularizeRectangularApertures(std::vector<std::uint8_t>& mask, unsigned width, unsigned height)
{
    if (!width || !height || mask.size() != static_cast<std::size_t>(width) * height)
    {
        return false;
    }
    const auto original = mask;
    const auto panes = aperture_detail::FindRectangularPanes(original, width, height);
    bool changed = false;
    for (const auto& pane : panes)
    {
        std::vector<unsigned> leftEdges, rightEdges;
        unsigned aligned = 0;
        for (const auto& other : panes)
        {
            const unsigned paneWidth = pane.right - pane.left + 1;
            const unsigned otherWidth = other.right - other.left + 1;
            if (std::max(paneWidth, otherWidth) * 3 > std::min(paneWidth, otherWidth) * 4 ||
                (&other != &pane && other.top <= pane.bottom && pane.top <= other.bottom))
            {
                continue;
            }
            const unsigned overlapLeft = std::max(pane.left, other.left);
            const unsigned overlapRight = std::min(pane.right, other.right);
            const unsigned smallerWidth = std::min(pane.right - pane.left, other.right - other.left);
            if (overlapRight <= overlapLeft || (overlapRight - overlapLeft) * 4 <= smallerWidth * 3)
            {
                continue;
            }
            ++aligned;
            leftEdges.insert(leftEdges.end(), other.leftEdges.begin(), other.leftEdges.end());
            rightEdges.insert(rightEdges.end(), other.rightEdges.begin(), other.rightEdges.end());
        }
        if (aligned < 2)
        {
            continue;
        }
        const unsigned left = aperture_detail::PrevailingEdge(leftEdges, width);
        const unsigned right = aperture_detail::PrevailingEdge(rightEdges, width);
        const unsigned top = aperture_detail::EdgeQuantile(pane.topEdges, 95);
        const unsigned bottom = aperture_detail::EdgeQuantile(pane.bottomEdges, 5);
        if (left >= right || top >= bottom)
        {
            continue;
        }
        for (const auto pixel : pane.pixels)
        {
            const unsigned x = pixel % width, y = pixel / width;
            if (x < left || x > right || y < top || y > bottom)
            {
                changed = changed || mask[pixel] != 0;
                mask[pixel] = 0;
            }
        }
        // Complete only the outer contour. Preserve opaque artwork and leading in the interior.
        const unsigned border = std::max(2u, std::min(right - left, bottom - top) / 8);
        for (unsigned y = top; y <= bottom; ++y)
        {
            for (unsigned x = left; x <= right; ++x)
            {
                const unsigned pixel = y * width + x;
                const unsigned edgeDistance = std::min({x - left, right - x, y - top, bottom - y});
                if (original[pixel] >= 128 || edgeDistance < border)
                {
                    changed = changed || mask[pixel] != 255;
                    mask[pixel] = 255;
                }
            }
        }
    }
    return changed;
}
} // namespace ws
