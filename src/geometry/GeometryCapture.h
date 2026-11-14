// Capture supported live exterior and interior draw data.
#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
class MotionCapture;

struct SelectionStats
{
    unsigned segmented{}, hiddenTriangles{}, meshLOD{}, refraction{}, effects{}, effectFades{};
};
enum class GeometryUse
{
    Exterior,
    InteriorGlass
};
// Copies supported engine geometry into retained, engine-independent draw data.
std::optional<Draw> CaptureGeometry(RE::BSGeometry* geometry, RE::FormID owner,
                                    GeometryUse use, SelectionStats* selection = nullptr,
                                    MotionCapture* motion = nullptr, const RE::TESWaterForm* waterType = nullptr);
// Capture the index buffers and replayable bone palette of each complete skin partition.
std::vector<Draw> CaptureSkinnedGeometry(RE::BSGeometry& geometry, RE::FormID owner, MotionCapture& motion,
                                         SelectionStats* selection);
} // namespace ws
