#pragma once
#include "config/Config.h"
#include "scene/FrameSource.h"

namespace ws
{
class RenderPipeline;
class Renderer final
{
  public:
    Renderer(const Config& settings, FrameSource& frames);
    ~Renderer();
    static Renderer& Get();
    bool Install();
    void Render(IDXGISwapChain* swap);

  private:
    FrameSource& frames;
    std::unique_ptr<RenderPipeline> pipeline;
};
} // namespace ws
