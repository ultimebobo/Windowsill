// Declare the passes and per-frame state used to render through a window.
#pragma once
#include "rendering/DrawBindings.h"
#include "rendering/ShadowPass.h"
#include "windows/WindowMapping.h"

namespace ws
{
class RenderPipeline final
{
  public:
    // Bind the pipeline to the startup configuration.
    explicit RenderPipeline(const Config& settings)
        : settings(settings), bindings(gpu, settings), windowMapping(settings)
    {
    }
    // Drop cached aperture, shadow, and mapping work for the previous room.
    void ResetTransient()
    {
        shadows.ResetPending();
        bindings.ClearApertures();
        windowMapping.Reset();
    }
    // Render the retained scenery through the room's visible glass.
    void Render(IDXGISwapChain* swap, const std::shared_ptr<const Frame>& packet, RE::NiCamera& camera,
                ID3D11ShaderResourceView* gameDepth, double animationTime,
                const std::optional<GlassSettings>& glassPreview);

  private:
    struct FrameState
    {
        RenderParams params{};
        D3D11_VIEWPORT viewport{};
        Mat4 exteriorClip{};
        Mat4 portal{};
        D3D11_RECT bounds{};
        std::vector<const Draw*> visiblePanes;
        double animationTime{}, animationElapsed{};
        bool stableCamera{};
        unsigned proxyDraws{}, outdoorDraws{}, distantDraws{}, paneDraws{}, unowned{}, revealDraws{},
            decalDraws{}, weatherParticles{};
    };
    // Initialize camera and shader constants using this frame's glass settings.
    bool PrepareFrame(FrameState& state, const Frame& frame, RE::NiCamera& camera, ID3D11Texture2D& back,
                      double animationTime, const GlassSettings& glass);
    // Bind common state for subsequent passes.
    void BindPipeline(const FrameState& state);
    // Mark glass openings and shell reveals.
    void RenderEntryPlanes(FrameState& state, const Frame& frame, ID3D11ShaderResourceView* gameDepth);
    // Draw the retained sky and prepare the exterior depth target.
    bool RenderSky(FrameState& state, const Frame& frame);
    // Draw retained outdoor geometry through the mapped window.
    void RenderScenery(FrameState& state, const Frame& frame, ID3D11ShaderResourceView* gameDepth);
    // Draw exterior precipitation behind the glass.
    void RenderWeather(FrameState& state, const Frame& frame);
    // Blend the exterior and original glass into the game's frame.
    void CompositeGlass(FrameState& state, ID3D11ShaderResourceView* gameDepth,
                        ID3D11RenderTargetView* backRTV);
    // Report per-room rendering statistics.
    void LogFrame(const FrameState& state, const Frame& frame, const RE::NiCamera& camera);
    const Config& settings;
    RenderDevice gpu;
    DrawBindings bindings;
    ShadowPass shadows;
    WindowMapping windowMapping;
    bool failed{};
    RE::FormID loggedCell{};
};
} // namespace ws
