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
    unsigned segmentCaches{}, dirtySegments{};
    std::array<unsigned, 6> treeCaptureStages{};
    unsigned missingDiffuse{}, renderTargetMaterials{};
    unsigned probeBytes{};
    bool captureProbes{};
    std::array<unsigned, 5> lodRootDraws{};
    std::array<unsigned, 5> lodRootChildren{};
    std::array<unsigned, 5> lodRootGeometries{}, lodRootHiddenGeometry{};
    std::array<bool, 5> lodRootPresent{}, lodRootCulled{};
    std::array<unsigned, 16> unsupportedGeometry{};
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
// Expand supported native distant-tree instances into retained rigid draws using their shared atlas.
std::vector<Draw> CaptureDistantTrees(RE::BSGeometry& geometry, SelectionStats* selection,
                                      RetainedTextureCache* textures);
// Sample private effect interpolators between slices and normalize phases to the snapshot clock.
IncrementalTask CaptureEffectAnimationIncrementally(std::vector<EffectCurve>& curves,
                                                    RE::NiPointer<RE::BSShaderProperty> property,
                                                    double animationOrigin);
} // namespace ws
