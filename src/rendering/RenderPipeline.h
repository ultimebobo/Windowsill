// Declare the passes and per-frame state used to render through a window.
#pragma once
#include "rendering/DrawBindings.h"
#include "rendering/ShadowPass.h"
#include "rendering/SceneryReplay.h"
#include "core/AsyncFileWriter.h"
#include "rendering/SceneryReplayWindow.h"
#include "windows/WindowMapping.h"

namespace ws
{
class SettingsStore;

struct SceneView
{
    ID3D11RenderTargetView* color;
    ID3D11ShaderResourceView* depth;
    unsigned screenWidth, screenHeight;
    float widthRatio, heightRatio;
    float jitterX, jitterY;
};

class RenderPipeline final
{
  public:
    // Bind render components to a render-thread copy of the configuration.
    RenderPipeline(const Config& initial, const SettingsStore& live)
        : settings(initial), live(live), bindings(gpu, settings), windowMapping(settings)
    {
    }
    // Drop cached aperture, shadow, and mapping work for the previous room.
    void ResetTransient()
    {
        shadows.ResetPending();
        bindings.ClearApertures();
        windowMapping.Reset();
        replayWindow.Reset();
    }
    // Arm an exact-view capture after the user enables diagnostics at the affected window.
    void RequestSceneryReplay()
    {
        replayCaptured = false;
        replayWindow.Reset();
    }
    // Render the retained scenery through the room's visible glass.
    void Render(const SceneView& scene, const std::shared_ptr<const Frame>& packet, RE::NiCamera& camera,
                double animationTime);

  private:
    struct FrameState
    {
        RenderParams params{};
        D3D11_VIEWPORT viewport{};
        unsigned colorWidth{}, colorHeight{};
        Mat4 exteriorClip{};
        Mat4 portal{};
        D3D11_RECT bounds{};
        std::vector<const Draw*> visiblePanes;
        double animationTime{}, animationElapsed{};
        bool stableCamera{};
        unsigned outdoorDraws{}, distantDraws{}, paneDraws{}, unowned{}, decalDraws{}, weatherParticles{};
        unsigned waterDraws{};
        bool logScenery{};
        std::unordered_set<const Draw*> diagnosedScenery;
        std::shared_ptr<SceneryReplay> replay;
        unsigned replayWindow{};
        bool measureReplayWindows{}, recordReplayWindow{};
        ReplayWindowKey replayKey{};
    };
    // Initialize camera and shader constants using this frame's glass settings.
    bool PrepareFrame(FrameState& state, const Frame& frame, RE::NiCamera& camera, const SceneView& scene,
                      DXGI_FORMAT colorFormat, double animationTime, const GlassSettings& glass);
    // Bind common state for subsequent passes.
    void BindPipeline(const FrameState& state);
    // Mark glass pixels used by exterior precipitation.
    void RenderWeatherAperture(FrameState& state);
    // Draw the retained sky and prepare the exterior depth target.
    bool RenderSky(FrameState& state, const Frame& frame);
    // Draw retained outdoor geometry through the mapped window.
    void RenderScenery(FrameState& state, const Frame& frame);
    // Shade water and record its depth for later draws.
    void RenderWater(FrameState& state, const std::vector<const Draw*>& water);
    // Draw exterior precipitation behind the glass.
    void RenderWeather(FrameState& state, const Frame& frame);
    // Blend the exterior and original glass into the game's frame.
    void CompositeGlass(FrameState& state, const SceneView& scene);
    // Report per-room rendering statistics.
    void LogFrame(const FrameState& state, const Frame& frame, const RE::NiCamera& camera);
    Config settings;
    const SettingsStore& live;
    std::shared_ptr<const LiveSettings> appliedSettings;
    RenderDevice gpu;
    DrawBindings bindings;
    ShadowPass shadows;
    WindowMapping windowMapping;
    bool failed{};
    RE::FormID loggedCell{};
    bool replayCaptured{};
    std::future<bool> replayWrite;
    SceneryReplayWindow replayWindow;
};
} // namespace ws
