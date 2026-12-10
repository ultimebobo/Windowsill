// Validate the active room and pass Skyrim's scene targets to the compositor.
#pragma once
#include "config/Config.h"
#include "scene/FrameSource.h"

namespace ws
{
class RenderPipeline;
class SettingsStore;
class Renderer final
{
  public:
    // Bind configuration and captured frames to the engine-facing renderer.
    Renderer(const Config& settings, const SettingsStore& live, FrameSource& frames);
    // Release the owned compositor.
    ~Renderer();
    // Access the renderer retained for the life of the game process.
    static Renderer& Get();
    // Render the current window view at the scene-to-image-space handoff.
    void Render();

  private:
    const SettingsStore& live;
    FrameSource& frames;
    std::unique_ptr<RenderPipeline> pipeline;
    bool previousDiagnostics{}, exteriorViewCaptured{};
};
} // namespace ws
