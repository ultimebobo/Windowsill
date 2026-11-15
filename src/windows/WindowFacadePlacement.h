// Share window run extraction and portal updates between facade refinements.
#pragma once
#include "windows/FacadeMapping.h"

namespace ws
{
// Resolve a complete one-to-one layout from measured openings independently of the doorway pose.
void RegisterWindowLayout(const WindowMatchReport& report, std::span<WindowPlacement> placements);

// Split rows at large gaps and changes in the wall plane.
std::vector<std::span<const size_t>> FacadeRuns(std::span<const WindowRow> rows,
                                                std::span<const WindowSurface> surfaces);

// Store the same refined portal for every pane belonging to one physical opening.
void StoreRefinedWindowView(size_t index, const WindowView& view, const WindowMatchReport& report,
                            std::span<WindowPlacement> placements,
                            WindowPlacementMethod method = WindowPlacementMethod::Neighborhood,
                            bool registeredFacade = false);

// Fit equally spaced views inside one measured aperture in signed row order.
void StoreSharedWindowSlots(std::span<const size_t> run, size_t target,
                            std::span<const WindowSurface> outside, const WindowMatchReport& report,
                            std::vector<WindowView>& views, std::span<WindowPlacement> placements);
} // namespace ws
