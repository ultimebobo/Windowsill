// Capture supported live exterior and interior draw data.
#pragma once
#include "scene/SceneTypes.h"
#include "core/IncrementalTask.h"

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
std::optional<Draw> CaptureGeometry(RE::BSGeometry* geometry, RE::FormID owner, GeometryUse use,
                                    SelectionStats* selection = nullptr, MotionCapture* motion = nullptr,
                                    const RE::TESWaterForm* waterType = nullptr,
                                    const std::vector<EffectCurve>* animation = nullptr,
                                    RetainedTextureCache* textures = nullptr);
// Capture the index buffers and replayable bone palette of each complete skin partition.
std::vector<Draw> CaptureSkinnedGeometry(RE::BSGeometry& geometry, RE::FormID owner, MotionCapture& motion,
                                         SelectionStats* selection,
                                         const std::vector<EffectCurve>* animation = nullptr,
                                         RetainedTextureCache* textures = nullptr);
// Sample private effect interpolators between slices and normalize phases to the snapshot clock.
IncrementalTask CaptureEffectAnimationIncrementally(std::vector<EffectCurve>& curves,
                                                    RE::NiPointer<RE::BSShaderProperty> property,
                                                    double animationOrigin);
} // namespace ws
