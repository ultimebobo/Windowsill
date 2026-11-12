// Run window correspondence and facade fitting for captured scene geometry.
#include "windows/WindowPlacementRules.h"

namespace ws
{
// Run the same complete placement pipeline for live geometry and numeric replays.
std::vector<WindowPlacement> PlaceWindows(const WindowPlacementInput& input, WindowMatchReport& report,
                                          FacadeMeshes walls, FacadeMeshes preferredWalls)
{
    std::vector<std::uint32_t> exteriorOwners;
    if (input.outsideSources.size() == input.outside.size())
    {
        exteriorOwners.reserve(input.outsideSources.size());
        for (const auto& source : input.outsideSources)
        {
            exteriorOwners.push_back(source.owner);
        }
    }
    auto placements = AlignWindows(input.inside, input.outside, input.doorPortal, input.hostVolume,
                                   input.entrance, &report, input.framedCircles, exteriorOwners);
    ClampWindowFacades(report, placements, walls, preferredWalls);
    return placements;
}
} // namespace ws
