// Copy animation tracks from the loaded scene into the retained draw hierarchy.
#pragma once
#include "geometry/ObjectMotion.h"
#include <cstdint>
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
    // Capture the geometry node and its parents if one of them moves.
    bool CaptureRigid(RE::NiAVObject& geometry, Draw& draw);
    // Capture the partition's bone hierarchy and inverse bind transforms.
    bool CaptureSkin(RE::NiSkinInstance& skin, std::span<const std::uint16_t> palette, Draw& draw);

  private:
    // Resolve the controller affecting this node and sample it once per snapshot.
    std::shared_ptr<const TransformTrack> TrackFor(RE::NiAVObject& node);
    // Copy the path from the scene root to a node, sharing parents within a draw.
    unsigned AddNode(RE::NiAVObject& node, ObjectMotion& motion,
                     std::unordered_map<RE::NiAVObject*, unsigned>& indices, unsigned depth = 0);
    std::unordered_map<RE::NiAVObject*, std::shared_ptr<const TransformTrack>> tracks;
};
} // namespace ws
