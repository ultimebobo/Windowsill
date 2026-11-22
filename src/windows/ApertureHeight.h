// Reconstruct relative surface relief from signed tangent-space normals using bounded multigrid integration.
#pragma once
#include "EdgeAperture.h"

namespace ws::aperture_height
{
struct Grid
{
    unsigned width, height;
    float screening;
    std::vector<float> values, right;
    // Allocate a zero-mean Poisson grid at the requested scale.
    Grid(unsigned w, unsigned h, float regularization)
        : width(w), height(h), screening(regularization), values(std::size_t(w) * h), right(values.size())
    {
    }
};

// Apply the positive Neumann Laplacian without introducing artificial atlas-border heights.
inline float Laplacian(const Grid& grid, unsigned x, unsigned y)
{
    const unsigned pixel = y * grid.width + x;
    float value = grid.screening * grid.values[pixel];
    if (x)
    {
        value += grid.values[pixel] - grid.values[pixel - 1];
    }
    if (x + 1 < grid.width)
    {
        value += grid.values[pixel] - grid.values[pixel + 1];
    }
    if (y)
    {
        value += grid.values[pixel] - grid.values[pixel - grid.width];
    }
    if (y + 1 < grid.height)
    {
        value += grid.values[pixel] - grid.values[pixel + grid.width];
    }
    return value;
}

// Relax independent checkerboard cells while retaining the natural normal-map boundary condition.
inline void Smooth(Grid& grid, unsigned passes)
{
    for (unsigned pass = 0; pass < passes; ++pass)
    {
        for (unsigned color = 0; color < 2; ++color)
        {
            for (unsigned y = 0; y < grid.height; ++y)
            {
                for (unsigned x = (y + color) % 2; x < grid.width; x += 2)
                {
                    const unsigned pixel = y * grid.width + x;
                    float sum = 0;
                    unsigned degree = 0;
                    if (x)
                    {
                        sum += grid.values[pixel - 1];
                        ++degree;
                    }
                    if (x + 1 < grid.width)
                    {
                        sum += grid.values[pixel + 1];
                        ++degree;
                    }
                    if (y)
                    {
                        sum += grid.values[pixel - grid.width];
                        ++degree;
                    }
                    if (y + 1 < grid.height)
                    {
                        sum += grid.values[pixel + grid.width];
                        ++degree;
                    }
                    if (degree)
                    {
                        grid.values[pixel] = (sum + grid.right[pixel]) / (degree + grid.screening);
                    }
                }
            }
        }
    }
}

// Correct low-frequency integration error on progressively coarser grids.
inline void Cycle(Grid& fine)
{
    if (std::min(fine.width, fine.height) <= 4)
    {
        Smooth(fine, 128);
        return;
    }
    Smooth(fine, 3);
    Grid coarse(fine.width / 2, fine.height / 2, fine.screening * 4);
    for (unsigned y = 0; y < coarse.height; ++y)
    {
        for (unsigned x = 0; x < coarse.width; ++x)
        {
            float residual = 0;
            for (unsigned dy = 0; dy < 2; ++dy)
            {
                for (unsigned dx = 0; dx < 2; ++dx)
                {
                    const unsigned fx = x * 2 + dx, fy = y * 2 + dy;
                    residual += fine.right[fy * fine.width + fx] - Laplacian(fine, fx, fy);
                }
            }
            coarse.right[y * coarse.width + x] = residual;
        }
    }
    Cycle(coarse);
    for (unsigned y = 0; y < fine.height; ++y)
    {
        for (unsigned x = 0; x < fine.width; ++x)
        {
            const float cx = (float(x) - .5f) * .5f, cy = (float(y) - .5f) * .5f;
            const int left = int(std::floor(cx)), top = int(std::floor(cy));
            const float tx = cx - left, ty = cy - top;
            float correction = 0;
            for (int dy = 0; dy < 2; ++dy)
            {
                for (int dx = 0; dx < 2; ++dx)
                {
                    const unsigned px = std::clamp(left + dx, 0, int(coarse.width) - 1),
                                   py = std::clamp(top + dy, 0, int(coarse.height) - 1);
                    correction +=
                        coarse.values[py * coarse.width + px] * (dx ? tx : 1 - tx) * (dy ? ty : 1 - ty);
                }
            }
            fine.values[y * fine.width + x] += correction;
        }
    }
    Smooth(fine, 3);
}
} // namespace ws::aperture_height

namespace ws
{
// Recover relative height after removing the prevailing flat-normal encoding bias.
inline std::vector<float> ReconstructApertureHeight(const std::vector<ApertureFeature>& features,
                                                    unsigned width, unsigned height)
{
    if (!width || !height || features.size() != std::size_t(width) * height)
    {
        return {};
    }
    std::vector<unsigned> histogram(65536);
    for (const auto& feature : features)
    {
        ++histogram[feature.normalX * 256 + feature.normalY];
    }
    const unsigned mode = unsigned(std::max_element(histogram.begin(), histogram.end()) - histogram.begin());
    const float biasX = (mode / 256) / 127.5f - 1, biasY = (mode % 256) / 127.5f - 1;
    std::vector<std::array<float, 2>> gradient(features.size());
    for (unsigned pixel = 0; pixel < features.size(); ++pixel)
    {
        const float nx = features[pixel].normalX / 127.5f - 1 - biasX,
                    ny = features[pixel].normalY / 127.5f - 1 - biasY;
        const float nz = std::sqrt(std::max(.04f, 1 - nx * nx - ny * ny));
        gradient[pixel] = {std::clamp(-nx / nz, -4.f, 4.f), std::clamp(ny / nz, -4.f, 4.f)};
    }
    // Height gradients have matching cross-partials. Infer the convention from
    // that constraint so either authored normal-map Y direction is supported.
    double agreement = 0;
    for (unsigned y = 1; y + 1 < height; ++y)
    {
        for (unsigned x = 1; x + 1 < width; ++x)
        {
            const unsigned pixel = y * width + x;
            const double dx = double(features[pixel + width].normalX) - features[pixel - width].normalX;
            const double dy = double(features[pixel + 1].normalY) - features[pixel - 1].normalY;
            agreement -= dx * dy;
        }
    }
    if (agreement <= 0)
    {
        for (auto& value : gradient)
        {
            value[1] = -value[1];
        }
    }
    const float support = std::max(8.f, std::min(width, height) / 32.f);
    aperture_height::Grid grid(width, height, 1 / (support * support));
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const unsigned pixel = y * width + x;
            if (x + 1 < width)
            {
                const float slope = (gradient[pixel][0] + gradient[pixel + 1][0]) * .5f;
                grid.right[pixel] -= slope;
                grid.right[pixel + 1] += slope;
            }
            if (y + 1 < height)
            {
                const float slope = (gradient[pixel][1] + gradient[pixel + width][1]) * .5f;
                grid.right[pixel] -= slope;
                grid.right[pixel + width] += slope;
            }
        }
    }
    for (unsigned cycle = 0; cycle < 12; ++cycle)
    {
        aperture_height::Cycle(grid);
    }
    return grid.values;
}
} // namespace ws
