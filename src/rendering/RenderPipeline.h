#pragma once
#include "rendering/DrawBindings.h"
#include "rendering/ShadowPass.h"
#include "windows/WindowMapping.h"

namespace ws
{
class RenderPipeline final
{
  public:
    explicit RenderPipeline(const Config& settings)
        : settings(settings), bindings(gpu, settings), windowMapping(settings)
    {
    }
    void ResetTransient()
    {
        shadows.ResetPending();
        bindings.ClearApertures();
        windowMapping.Reset();
    }
    void Render(IDXGISwapChain* swap, const std::shared_ptr<const Frame>& packet, RE::NiCamera& camera,
                ID3D11ShaderResourceView* gameDepth, double animationTime);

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
    bool PrepareFrame(FrameState& state, const Frame& frame, RE::NiCamera& camera, ID3D11Texture2D& back,
                      double animationTime);
    void BindPipeline(const FrameState& state);
    void RenderEntryPlanes(FrameState& state, const Frame& frame, ID3D11ShaderResourceView* gameDepth);
    bool RenderSky(FrameState& state, const Frame& frame);
    void RenderScenery(FrameState& state, const Frame& frame, ID3D11ShaderResourceView* gameDepth);
    void RenderWeather(FrameState& state, const Frame& frame);
    void CompositeGlass(FrameState& state, ID3D11ShaderResourceView* gameDepth,
                        ID3D11RenderTargetView* backRTV);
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
