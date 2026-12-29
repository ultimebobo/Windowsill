// Identify captured walls and trim that can contribute to window placement.
#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
// Only solid meshes with readable positions supply facade planes.
inline bool IsOpaqueFacadeDraw(const Draw& draw)
{
    return draw.structure && draw.fullPrecision && draw.surface.x < 0;
}

// Only small static details can refine a window reveal.
inline bool IsFacadeDetailDraw(const Draw& draw)
{
    return draw.facadeDetail && !draw.windowCandidate && draw.radius <= 256 && draw.fullPrecision;
}
} // namespace ws
