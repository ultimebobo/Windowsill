// Preserve clean authored enclosures when source material evidence already determines their boundaries.
#pragma once
#include "EdgeAperture.h"

namespace ws
{
// Recognize completed rectangular panes without accepting fragmented seeds, opaque holes, or clipped regions.
inline bool HasCompleteRectangularApertures(const std::vector<std::uint8_t>& mask, unsigned width,
                                            unsigned height)
{
    std::size_t glassArea = 0, enclosedArea = 0;
    unsigned enclosures = 0;
    for (const auto& region : aperture_edges::FindRegions(mask, width, height))
    {
        glassArea += region.pixels.size();
        const unsigned columns = region.right - region.left, rows = region.bottom - region.top;
        if (region.left == 0 || region.top == 0 || region.right == width || region.bottom == height ||
            columns < 4 || rows < 4 || region.pixels.size() < 64)
        {
            continue;
        }
        if (region.pixels.size() >= .98 * columns * rows)
        {
            enclosedArea += region.pixels.size();
            ++enclosures;
        }
    }
    return enclosures && enclosedArea >= .98 * glassArea;
}

// Retain reliable material boundaries and smooth coarse emission instead of replacing them with learned
// estimates.
inline bool HasReliableApertureEvidence(const std::vector<std::uint8_t>& mask,
                                        const std::vector<ApertureFeature>& features, unsigned width,
                                        unsigned height, unsigned sourceFlags)
{
    if (features.size() != std::size_t(width) * height || mask.size() != features.size() || !width || !height)
    {
        return false;
    }
    const unsigned kind = (sourceFlags >> 8) & 255;
    if (kind == 4 || kind == 6 || kind == 7 || kind == 9 || (kind == 8 && !(sourceFlags & 65536)))
    {
        return true;
    }
    if (kind != 8 || (sourceFlags & 5) != 5)
    {
        return false;
    }
    if (HasCompleteRectangularApertures(mask, width, height))
    {
        return true;
    }
    if (width < 3 || height < 3)
    {
        return false;
    }
    double horizontal = 0, vertical = 0;
    unsigned minimum = 255, maximum = 0;
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const unsigned pixel = y * width + x;
            const int value = features[pixel].glow;
            minimum = std::min(minimum, unsigned(value));
            maximum = std::max(maximum, unsigned(value));
            if (x && x + 1 < width)
            {
                horizontal += std::abs(int(features[pixel - 1].glow) - 2 * value + features[pixel + 1].glow);
            }
            if (y && y + 1 < height)
            {
                vertical +=
                    std::abs(int(features[pixel - width].glow) - 2 * value + features[pixel + width].glow);
            }
        }
    }
    const double curvature = horizontal / ((width - 2) * height) + vertical / ((height - 2) * width);
    return maximum - minimum >= 64 && curvature < 1;
}
} // namespace ws
