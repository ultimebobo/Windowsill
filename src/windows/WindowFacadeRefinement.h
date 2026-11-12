// Refine facade correspondence with independent projections, repeated bays, and building ownership.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace ws
{
struct Vec3;
struct WindowSurface;
struct WindowOpening;
struct WindowMatchReport;
struct WindowPlacement;

// Find glazing that agrees with the doorway projection along the wall and in height.
void RefineProjectedWindowViews(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                                std::span<const WindowSurface> pieces, Vec3 entrance,
                                const std::vector<bool>& curved, const std::vector<bool>& reserved,
                                const WindowMatchReport& report, float scale,
                                std::vector<WindowPlacement>& placements);

// Repair windows that form a repeating row indoors but were scattered across exterior rows.
void RefineRegularWindowRuns(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                             const std::vector<bool>& curved, const WindowMatchReport& report, float scale,
                             std::vector<WindowPlacement>& placements);

// Use a measured lower opening to keep the top row on the same building piece.
void RefineWindowStackTops(const std::vector<WindowOpening>& raw, std::span<const WindowSurface> inside,
                           std::span<const WindowSurface> outside,
                           std::span<const std::uint32_t> exteriorOwners, const WindowMatchReport& report,
                           float scale, std::vector<WindowPlacement>& placements);
// Carry a measured wall's registration around a nearby corner.
void RefineAdjacentFacades(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                           std::span<const std::uint32_t> exteriorOwners, const WindowMatchReport& report,
                           float scale, std::vector<WindowPlacement>& placements);

// Reconcile the final order of windows, using the same bays on stacked rows where possible.
void OrderWindowFacades(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                        const WindowMatchReport& report, float scale,
                        std::vector<WindowPlacement>& placements, bool shareTrackCoordinates = false);

// Reconcile flat facades using doorway, corner, band, and stack geometry.
void RefineFacadeTopology(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                          std::span<const std::uint32_t> exteriorOwners, Vec3 entrance,
                          const WindowMatchReport& report, float scale, bool allowParallelBands,
                          std::vector<WindowPlacement>& placements);
} // namespace ws
