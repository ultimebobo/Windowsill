#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
// The renderer consumes immutable frames without depending on scene discovery.
class FrameSource
{
  public:
    virtual ~FrameSource() = default;
    // A returned frame remains valid while the caller holds its shared ownership.
    // No frame is published during loading or while the scene is unavailable.
    virtual std::shared_ptr<const Frame> GetFrame() = 0;
};
} // namespace ws
