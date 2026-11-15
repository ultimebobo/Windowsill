// Publish retained render inputs and report when cell data is still settling.
#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
struct FramePublication
{
    std::shared_ptr<const Frame> frame;
    bool transitioning{};
};

// The renderer consumes immutable frames without depending on scene discovery.
class FrameSource
{
  public:
    virtual ~FrameSource() = default;
    // Sample transition state and acquire the current frame in one operation.
    virtual FramePublication GetFrame() = 0;
};
} // namespace ws
