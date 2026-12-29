// Store the retained native landscape quadrants that can cover displaced terrain LOD.
#pragma once
#include <array>
#include <cstdint>

namespace ws
{
struct TerrainPatch
{
    static constexpr float width = 2048.f;
    int x{}, y{};
};

// Match the two constant-buffer blocks consumed by the exterior vertex shaders.
struct alignas(16) TerrainCoverage
{
    static constexpr int side = 32;
    TerrainPatch origin;
    std::uint32_t active{}, reserved{};
    std::array<std::uint32_t, side> rows{};

    // Record a captured quadrant within the mask's outdoor grid.
    void Include(TerrainPatch patch)
    {
        const auto x = patch.x - origin.x, y = patch.y - origin.y;
        if (x >= 0 && x < side && y >= 0 && y < side)
        {
            rows[y] |= std::uint32_t{1} << x;
        }
    }
};
static_assert(sizeof(TerrainCoverage) == 16 + 32 * sizeof(std::uint32_t));
} // namespace ws
