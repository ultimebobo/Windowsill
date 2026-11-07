#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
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
                                    GeometryUse use, SelectionStats* selection = nullptr);
} // namespace ws
