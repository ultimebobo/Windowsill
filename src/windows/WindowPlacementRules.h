// Place captured windows through the same geometry pipeline used by the renderer.
#pragma once
#include "windows/WindowFacadeClamp.h"

namespace ws
{
struct WindowPlacementInput
{
    Mat4 doorPortal;
    HostVolume hostVolume;
    std::optional<Vec3> entrance;
    std::span<const WindowSurface> inside, outside;
    std::span<const MappingSource> insideSources, outsideSources;
    std::span<const FramedWindowCircle> framedCircles;
    HostVolume entranceVolume{};
    std::uint32_t entranceOwner{};
    std::span<const std::string> surroundingModels{};
};

// Infer window correspondence and resolve facade clearance.
std::vector<WindowPlacement> PlaceWindows(const WindowPlacementInput& input, WindowMatchReport& report,
                                          FacadeMeshes walls, FacadeMeshes preferredWalls = {},
                                          FacadeMeshes facadeDetails = {}, FacadeMeshes entranceWalls = {});
} // namespace ws
