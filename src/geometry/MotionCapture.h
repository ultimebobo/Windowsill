// Copy animation tracks from the loaded scene into the retained draw hierarchy.
#pragma once
#include "geometry/ObjectMotion.h"
#include <cstdint>
#include <optional>
#include <RE/N/NiAVObject.h>
#include "core/IncrementalTask.h"
#include "core/DeferredReleaseQueue.h"
#include <unordered_map>

namespace RE
{
class NiAVObject;
class NiSkinInstance;
} // namespace RE

namespace ws
{
struct Draw;

class MotionCapture
{
  public:
    // Relate tracks sampled in different update slices to one exterior animation clock.
    explicit MotionCapture(std::optional<double> origin = {}, DeferredReleaseQueue* retirement = nullptr)
        : retainedTracks(retirement), origin(origin), retainedOwners(retirement)
    {
    }
    // Sample all rigid and skin tracks cooperatively before converting the mesh.
    IncrementalTask Prepare(RE::BSGeometry& geometry);
    // Capture the geometry node and its parents if one of them moves.
    bool CaptureRigid(RE::NiAVObject& geometry, Draw& draw);
    // Capture the partition's bone hierarchy and inverse bind transforms.
    bool CaptureSkin(RE::NiSkinInstance& skin, std::span<const std::uint16_t> palette, Draw& draw);
    // Drop temporary live-node and sampler ownership between capture steps.
    IncrementalTask ReleaseInputs();

  private:
    // Prime a node's ancestry without keeping live iterators across scheduler slices.
    IncrementalTask PrepareNode(RE::NiPointer<RE::NiAVObject> node, unsigned depth = 0);
    // Resolve the controller affecting this node and sample it once per snapshot.
    std::shared_ptr<const TransformTrack> TrackFor(RE::NiAVObject& node);
    // Copy the path from the scene root to a node, sharing parents within a draw.
    unsigned AddNode(RE::NiAVObject& node, ObjectMotion& motion,
                     std::unordered_map<RE::NiAVObject*, unsigned>& indices, unsigned depth = 0);
    DeferredContainer<std::unordered_map<RE::NiAVObject*, std::shared_ptr<const TransformTrack>>> retainedTracks;
    std::optional<double> origin;
    DeferredContainer<std::vector<RE::NiPointer<RE::NiAVObject>>> retainedOwners;
};
} // namespace ws
