// Schedule room-window aperture passes separately from retained exterior surface rendering.
#include "rendering/RenderPipeline.h"
#include "scene/SceneryDiagnostics.h"
#include "config/SettingsStore.h"
#include "rendering/ProjectionPolicy.h"
#include "rendering/RoomDepth.h"
#include "rendering/WindowVisibility.h"
#include "core/ProcessLifetime.h"
#include "rendering/SceneryViewImage.h"

namespace ws
{
// Keep large GPU-input diagnostics independent of the mapping writer's pending text snapshot.
struct SceneryReplayWriter : AsyncFileWriter
{
};
// Render the captured room and its mapped windows in isolated D3D state.
void RenderPipeline::Render(const SceneView& scene, const std::shared_ptr<const Frame>& packet,
                            std::span<const SceneCamera> cameras, double animationTime)
{
    if (failed || cameras.empty() || cameras.size() > 2)
    {
        return;
    }
    if (replayWrite.valid() && replayWrite.wait_for(0s) == std::future_status::ready)
    {
        spdlog::info("Scenery replay write {}", replayWrite.get() ? "complete" : "failed");
    }
    const auto snapshot = live.Read();
    if (snapshot.current != appliedSettings)
    {
        if ((!settings.mappingDiagnostics && snapshot.current->mappingDiagnostics) ||
            (!settings.diagnostics && snapshot.current->diagnostics))
        {
            windowMapping.RequestDiagnostics();
        }
        static_cast<LiveSettings&>(settings) = *snapshot.current;
        appliedSettings = snapshot.current;
    }
    D3D11_RENDER_TARGET_VIEW_DESC colorView{};
    D3D11_SHADER_RESOURCE_VIEW_DESC depthView{};
    scene.color->GetDesc(&colorView);
    scene.depth->GetDesc(&depthView);
    if (colorView.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D || colorView.Texture2D.MipSlice != 0 ||
        depthView.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || depthView.Texture2D.MostDetailedMip != 0)
    {
        return;
    }
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    scene.color->GetResource(&resource);
    if (FAILED(resource.As(&texture)))
    {
        return;
    }
    D3D11_TEXTURE2D_DESC colorTexture{};
    texture->GetDesc(&colorTexture);
    const unsigned eyeCount = static_cast<unsigned>(cameras.size());
    const bool stereo = eyeCount == 2;
    const unsigned activeWidth = SceneViewportExtent(colorTexture.Width, stereo ? 0u : scene.screenWidth,
                                                     scene.widthRatio);
    const unsigned activeHeight = SceneViewportExtent(colorTexture.Height, stereo ? 0u : scene.screenHeight,
                                                      scene.heightRatio);
    if (activeWidth < eyeCount || !activeHeight)
    {
        return;
    }
    if (stereo)
    {
        ComPtr<ID3D11Texture2D> depthTexture;
        scene.depth->GetResource(resource.ReleaseAndGetAddressOf());
        if (FAILED(resource.As(&depthTexture)))
        {
            return;
        }
        D3D11_TEXTURE2D_DESC depthDescription{};
        depthTexture->GetDesc(&depthDescription);
        if (depthDescription.Width < activeWidth || depthDescription.Height < activeHeight)
        {
            return;
        }
    }
    ComPtr<ID3D11Device> currentDevice, depthDevice;
    scene.color->GetDevice(&currentDevice);
    scene.depth->GetDevice(&depthDevice);
    if (!currentDevice || depthDevice.Get() != currentDevice.Get())
    {
        return;
    }
    UINT formatSupport{};
    if (FAILED(currentDevice->CheckFormatSupport(colorView.Format, &formatSupport)) ||
        !(formatSupport & D3D11_FORMAT_SUPPORT_BLENDABLE))
    {
        return;
    }
    if (!gpu.device)
    {
        if (!gpu.Initialize(currentDevice.Get(), settings, true) || !shadows.Initialize(gpu.device.Get()))
        {
            failed = true;
            return;
        }
        spdlog::info("D3D11 renderer initialized: triple-buffered 4096-square shadows (192 MiB), bounded "
                     "batches, {}x anisotropic surfaces; composition before post-processing",
                     settings.anisotropy);
    }
    if (currentDevice.Get() != gpu.device.Get() ||
        !gpu.SetAnisotropy(settings.anisotropy) ||
        !gpu.Resize((colorTexture.Width + eyeCount - 1) / eyeCount, colorTexture.Height,
                    settings.exteriorSampleScale))
    {
        return;
    }
    bool saveView{};
    try
    {
        saveView = RecordFrame(scene, packet, cameras, activeWidth, activeHeight, colorView.Format,
                               animationTime, snapshot.EffectiveGlass());
    }
    catch (...)
    {
        // Submit queued readbacks and completed draws even if later CPU work throws.
        failed = !gpu.Submit();
        throw;
    }
    if (!gpu.Submit())
    {
        failed = true;
        return;
    }
    if (saveView)
    {
        if (const auto directory = SKSE::log::log_directory())
        {
            const auto result = SaveSceneryView(*gpu.immediate.Get(), *scene.color,
                                                *directory / "Windowsill-interior-view.dds");
            const auto position = cameras.front().position;
            spdlog::info("Interior diagnostic image: {:08X}; camera=({:.3f},{:.3f},{:.3f})",
                         static_cast<unsigned>(result), position.x, position.y, position.z);
        }
    }
}

// Keep window draws independent of immediate-context state tracking by the engine or other renderers.
bool RenderPipeline::RecordFrame(const SceneView& scene, const std::shared_ptr<const Frame>& packet,
                                 std::span<const SceneCamera> cameras, unsigned activeWidth,
                                 unsigned activeHeight, DXGI_FORMAT colorFormat, double animationTime,
                                 const GlassSettings& glass)
{
    const unsigned eyeCount = static_cast<unsigned>(cameras.size());
    const auto& windows = windowMapping.Update(*packet, gpu, bindings);
    if (revealedCell != packet->cell || revealedSnapshot.lock() != packet->exterior)
    {
        windowReveal.Reset();
        occlusion = {};
        revealedSnapshot = packet->exterior;
        revealedCell = packet->cell;
    }
    windowReveal.Advance(std::span<const MappedWindow>(windows), WindowReveal::Clock::now());
    if (windows.empty())
    {
        return false;
    }
    const auto depth = ResolveRoomDepth(*gpu.immediate.Get(), *scene.depth, cameras.front().reversedRoomDepth);
    if (!depth)
    {
        return false;
    }
    auto compositingScene = scene;
    compositingScene.depth = depth.Get();
    bool saveView{};
    std::optional<RenderParams> shadowParams;
    for (unsigned eye = 0; eye < eyeCount; ++eye)
    {
        saveView = RenderView(compositingScene, packet, windows, cameras[eye],
                              SceneViewportForEye(activeWidth, activeHeight, eyeCount, eye), colorFormat,
                              animationTime, glass, eye, shadowParams) || saveView;
    }
    return saveView;
}

// Draw a single eye, keeping screen-space work local until the final scene composite.
bool RenderPipeline::RenderView(const SceneView& scene, const std::shared_ptr<const Frame>& packet,
                                std::span<const MappedWindow> windows, const SceneCamera& camera,
                                SceneViewport color, DXGI_FORMAT colorFormat, double animationTime,
                                const GlassSettings& glass, unsigned eye,
                                std::optional<RenderParams>& shadowParams)
{
    FrameState state;
    state.viewport = {0, 0, static_cast<float>(gpu.width), static_cast<float>(gpu.height), 0, 1};
    state.color = color;
    const bool hasPrecipitation = std::any_of(packet->particles.begin(), packet->particles.end(),
                                              [](const auto& layer) { return layer.texture && layer.count; });
    const bool captureReplay = eye == 0 && settings.diagnostics && !replayCaptured;
    if (captureReplay)
    {
        replayWindow.Poll(*gpu.immediate.Get());
        state.measureReplayWindows = replayWindow.NeedsMeasurement();
    }

    const float privatePixelsPerScenePixel = std::max(float(gpu.width) / color.width,
                                                      float(gpu.height) / color.height);
    const float padding = std::ceil((glass.distortionPixels + 2) * privatePixelsPerScenePixel);
    const WindowVisibility visibility(camera.glassView, camera.glassOrigin, gpu.width, gpu.height, padding,
                                      camera.reversedRoomDepth);
    auto& history = occlusion[eye];
    history.BeginView();
    if (!captureReplay)
    {
        state.occlusion = &history;
    }
    std::vector<WindowPassPane> probes;
    std::vector<WindowSceneryPass> passes;
    for (std::size_t index = 0; index < windows.size(); ++index)
    {
        const auto& window = windows[index];
        const auto bounds = visibility.Bounds(window.pane.center, window.pane.radius, window.roomNormal,
                                              window.renderSize);
        if (!bounds)
        {
            continue;
        }
        const float opacity = windowReveal.Opacity(window.revealId);
        if (opacity <= 0)
        {
            continue;
        }
        if (state.occlusion && !history.NeedsScenery(*gpu.immediate.Get(), window.revealId))
        {
            probes.push_back({index, *bounds, opacity});
            continue;
        }
        const WindowSceneryView view{
            window.portal, WindowExteriorClipPlane(window.portal, window.pane.center, window.roomNormal,
                                                   window.exteriorClearance)};
        const bool recordWindow = captureReplay && replayWindow.Matches({window.pane.center, window.portal});
        AddWindowSceneryPass(passes, view, {index, *bounds, opacity}, hasPrecipitation, recordWindow);
    }
    if (passes.empty() && probes.empty())
    {
        return false;
    }
    if (indexedScenery.lock() != packet->exterior)
    {
        sceneryVisibility.Build(std::span<const Draw>(packet->exterior->geometry));
        indexedScenery = packet->exterior;
    }
    if (captureReplay && replayWindow.Ready())
    {
        state.replay = std::make_shared<SceneryReplay>();
    }

    if (!PrepareFrame(state, *packet, camera, colorFormat, animationTime, glass))
    {
        return false;
    }
    BindPipeline(state);
    if (!probes.empty())
    {
        state.probing = true;
        CompositeGlass(state, scene, camera, windows, probes);
        state.probing = false;
        if (passes.empty())
        {
            return false;
        }
        BindPipeline(state);
    }
    if (shadowParams)
    {
        state.params.shadowView = shadowParams->shadowView;
        state.params.previousShadowView = shadowParams->previousShadowView;
        state.params.shadow = shadowParams->shadow;
        state.params.shadowBlend = shadowParams->shadowBlend;
    }
    else
    {
        if (!shadows.Render(packet, gpu, bindings, state.params, state.viewport, state.animationElapsed))
        {
            return false;
        }
        shadowParams = state.params;
    }
    const auto baseline = state.params;
    for (const auto& pass : passes)
    {
        state.params = baseline;
        state.params.exteriorDepth.z = 1;
        state.portal = pass.view.portal;
        state.params.exteriorClipPlane = pass.view.clipPlane;
        // Sample the shadow map built in the common door coordinate system.
        if (!AlignWindowParameters(state.params, packet->portal, state.portal))
        {
            continue;
        }
        state.recordReplayWindow = pass.isolated;
        if (state.recordReplayWindow)
        {
            state.replayKey = {windows[pass.panes.front().index].pane.center, state.portal};
        }
        const auto& bounds = pass.bounds;
        state.bounds = {bounds.left, bounds.top, bounds.right, bounds.bottom};
        state.exteriorClip =
            CropWindowClip(ExteriorDepthProjection(state.params.view, state.params.exteriorDepth.x) * state.portal,
                           2.f * bounds.left / gpu.width - 1, 1 - 2.f * bounds.bottom / gpu.height,
                           2.f * bounds.right / gpu.width - 1, 1 - 2.f * bounds.top / gpu.height);
        BindPipeline(state);
        gpu.context->RSSetState(gpu.windowRaster.Get());
        // Previous glass sampling must be unbound before the targets are reused.
        ID3D11ShaderResourceView* empty = nullptr;
        for (unsigned slot : {1u, 6u, 7u})
        {
            gpu.context->PSSetShaderResources(slot, 1, &empty);
        }
        if (hasPrecipitation)
        {
            RenderWeatherApertures(state, windows, pass.panes);
        }
        if (!RenderScenery(state, *packet))
        {
            return false;
        }
        ++state.sceneryPasses;
        if (hasPrecipitation)
        {
            for (const auto& pane : pass.panes)
            {
                RenderWeather(state, *packet, windows[pane.index].pane, pane.bounds);
            }
        }
        CompositeGlass(state, scene, camera, windows, pass.panes);
    }
    if (state.replay && state.replayWindow)
    {
        Mat4 exteriorFromRoom;
        if (Inverse(state.replayKey.portal, exteriorFromRoom))
        {
            const auto eye = Transform(exteriorFromRoom, camera.position);
            const auto forward = TransformDirection(
                exteriorFromRoom,
                {state.params.view.m[3][0], state.params.view.m[3][1], state.params.view.m[3][2]});
            spdlog::info("Recorded visible pane center=({:.3f},{:.3f},{:.3f}); exterior "
                         "eye=({:.3f},{:.3f},{:.3f}) forward=({:.6f},{:.6f},{:.6f})",
                         state.replayKey.center.x, state.replayKey.center.y, state.replayKey.center.z,
                         eye.x, eye.y, eye.z, forward.x, forward.y, forward.z);
        }
    }
    else if (state.replay)
    {
        replayWindow.Reset();
    }
    LogFrame(state, *packet, camera);
    return state.replay && state.replayWindow;
}

// Initialize the camera, exterior projection, and lighting constants.
bool RenderPipeline::PrepareFrame(FrameState& state, const Frame& frame, const SceneCamera& camera,
                                  DXGI_FORMAT colorFormat, double animationTime,
                                  const GlassSettings& glass)
{
    state.animationTime = animationTime;
    state.logScenery = settings.diagnostics && loggedCell != frame.cell;
    state.portal = frame.portal;
    state.bounds = {0, 0, LONG(gpu.width), LONG(gpu.height)};
    state.animationElapsed = animationTime - frame.exterior->animationTime;
    state.params.view = camera.view;
    state.params.depthJitter.z = float(state.color.width);
    state.params.depthJitter.w = float(state.color.height);
    if (!Inverse(state.params.view, state.params.inverseView) ||
        !Inverse(camera.glassView, state.inverseGlassView) ||
        !Inverse(frame.portal, state.params.skyBasis))
    {
        return false;
    }
    state.params.hostVolume = frame.hostVolume.worldToBox * state.params.skyBasis;

    state.params.exteriorDepth.x = SafeFloat(camera.nearPlane, 5, 0.1f, 128);
    state.params.exteriorDepth.w = 1;
    state.exteriorClip =
        ExteriorDepthProjection(state.params.view, state.params.exteriorDepth.x) * frame.portal;
    state.params.settings = {settings.brightness, glass.tint, glass.reflection, glass.distortionPixels};
    state.params.viewport = {1.0f / gpu.width, 1.0f / gpu.height, settings.depthTolerance, 0};
    state.params.camera = {camera.position.x, camera.position.y, camera.position.z,
                           static_cast<float>(std::fmod(state.animationTime, 16384.0))};
    const auto& e = frame.environment;
    state.params.upper = e.upper;
    state.params.lower = e.lower;
    state.params.fogColor = e.fogColor;
    state.params.fog = e.fog;
    state.params.sunlight = e.sunlight;
    state.params.ambient = e.ambient;
    state.params.precipitation = e.precipitation;
    const Vec3 sun = TransformDirection(frame.portal, {e.sunDirection.x, e.sunDirection.y, e.sunDirection.z});
    state.params.sunDirection = {sun.x, sun.y, sun.z, 0};
    const Vec3 light =
        TransformDirection(frame.portal, {e.lightDirection.x, e.lightDirection.y, e.lightDirection.z});
    state.params.lightDirection = {light.x, light.y, light.z, 0};
    state.params.sunDisk = e.sunDisk;
    state.params.fogNear = e.fogNear;
    state.params.skyMiddle = e.skyMiddle;
    state.params.directionalAmbient = e.directionalAmbient;
    state.params.imageSpace = e.imageSpace;
    state.params.imageGrade = e.imageGrade;
    state.params.imageTint = e.imageTint;
    state.params.shadow.w = e.directionalLighting ? 1.f : 0.f;
    state.params.glass = {glass.transmission, glass.roughness, glass.normalStrength, settings.leadCutoff};
    state.params.reflection = frame.reflection;
    state.params.reflection.w = glass.opacity;
    state.params.stainedGlass.x = glass.stainedGlassOpacity;
    const bool linearScene = settings.linearSceneColor || colorFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                             colorFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                             colorFormat == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
    state.params.quality = {static_cast<float>(settings.debugView), 0, 1 / frame.interiorScale,
                            linearScene ? 1.0f : 0.0f};
    std::array<ID3D11ShaderResourceView*, 4> cloudViews{};
    for (unsigned i = 0; i < 4; ++i)
    {
        state.params.clouds[i] = frame.clouds[i].params;
        state.params.cloudColors[i] = frame.clouds[i].color;
        cloudViews[i] = frame.clouds[i].texture.Get();
    }
    gpu.context->PSSetShaderResources(8, 4, cloudViews.data());
    return true;
}
// Set common pipeline state for the exterior rendering passes.
void RenderPipeline::BindPipeline(const FrameState& state)
{
    gpu.context->RSSetViewports(1, &state.viewport);
    gpu.context->RSSetState(gpu.raster.Get());
    gpu.context->RSSetScissorRects(1, &state.bounds);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.context->VSSetShader(gpu.vertex.Get(), nullptr, 0);
    auto* cb = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &cb);
    gpu.context->PSSetConstantBuffers(0, 1, &cb);
    auto* screen = gpu.screenSampler.Get();
    gpu.context->PSSetSamplers(1, 1, &screen);
    auto* skySampler = gpu.samplers[3].Get();
    gpu.context->PSSetSamplers(2, 1, &skySampler);
    auto* shadowSampling = gpu.shadowSampler.Get();
    gpu.context->PSSetSamplers(4, 1, &shadowSampling);
}
// Convert a window scissor to pixels in the supersampled scenery and depth targets.
D3D11_RECT RenderPipeline::ExteriorScissor(WindowRenderRect bounds) const
{
    const LONG scaleX = gpu.sceneWidth / gpu.width;
    const LONG scaleY = gpu.sceneHeight / gpu.height;
    return {bounds.left * scaleX, bounds.top * scaleY, bounds.right * scaleX, bounds.bottom * scaleY};
}

// Rasterize each pane's glass coverage into the shared precipitation mask.
void RenderPipeline::RenderWeatherApertures(const FrameState& state, std::span<const MappedWindow> windows,
                                            std::span<const WindowPassPane> panes)
{
    const float noOpening[4]{};
    gpu.context->ClearRenderTargetView(gpu.entryRTV.Get(), noOpening);
    auto* target = gpu.entryRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, 0xffffffff);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.entryPS.Get(), nullptr, 0);
    auto params = state.params;
    for (const auto& visible : panes)
    {
        const auto& window = windows[visible.index];
        const auto& pane = window.pane;
        const bool hasAperture = pane.autoAperture || pane.aperture < settings.apertures.size() ||
                                 window.apertureRight.w > 0;
        if (!hasAperture)
        {
            continue;
        }
        params.apertureCenter = window.apertureCenter;
        params.apertureRight = window.apertureRight;
        const auto& bounds = visible.bounds;
        const D3D11_RECT scissor{bounds.left, bounds.top, bounds.right, bounds.bottom};
        gpu.context->RSSetScissorRects(1, &scissor);
        if (bindings.PrepareDraw(pane, pane.world, params, state.animationElapsed, DrawCoverage::Aperture))
        {
            bindings.DrawRanges(pane);
        }
    }
}
// Draw retained scenery in the shared rectangle and shade sky where solid scenery left a gap.
bool RenderPipeline::RenderScenery(FrameState& state, const Frame& frame)
{
    gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, 0xffffffff);
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
    D3D11_VIEWPORT sceneViewport{0, 0, float(gpu.sceneWidth), float(gpu.sceneHeight), 0, 1};
    gpu.context->RSSetViewports(1, &sceneViewport);
    const auto bounds = ExteriorScissor({state.bounds.left, state.bounds.top, state.bounds.right, state.bounds.bottom});
    gpu.context->RSSetScissorRects(1, &bounds);
    state.params.viewport.x = 1.f / gpu.sceneWidth;
    state.params.viewport.y = 1.f / gpu.sceneHeight;
    if (state.recordReplayWindow)
    {
        state.replay->Window(++state.replayWindow, gpu.sceneWidth, gpu.sceneHeight, state.bounds);
    }
    state.params.exteriorDepth.y = 1;
    state.params.terrainCoverage = frame.exterior->terrainCoverage;
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    struct VisibleDraw
    {
        const Draw* draw;
        Mat4 world;
        float distance{};
    };
    const Vec3 eye = Transform(state.params.skyBasis,
                              {state.params.camera.x, state.params.camera.y, state.params.camera.z});
    auto renderDraw = [&](const VisibleDraw& visible, std::span<const Mat4> transforms = {})
    {
        const auto& draw = *visible.draw;
        std::array<Mat4, maxSkinBones> palette;
        std::size_t boneCount = 0;
        if (draw.skinOffset)
        {
            boneCount = draw.motion->bones.size();
            EvaluateSkin(*draw.motion, palette, transforms);
        }
        gpu.context->RSSetState(gpu.SceneryRasterizer(draw));
        if (bindings.PrepareDraw(draw, state.portal * visible.world, state.params, state.animationElapsed,
                                 DrawCoverage::Material, {palette.data(), boneCount}))
        {
            if (state.recordReplayWindow)
            {
                state.replay->Capture(gpu, draw, state.params, state.replayWindow);
            }
            bindings.DrawRanges(draw);
            ++state.outdoorDraws;
            state.distantDraws += draw.distant;
            state.decalDraws += draw.decal;
            if (state.logScenery && DiagnoseScenery(draw))
            {
                state.diagnosedScenery.insert(&draw);
            }
        }
    };
    const SphereFrustum frustum(state.exteriorClip);
    std::vector<VisibleDraw> distant, transparent, decals;
    std::vector<const Draw*> water;
    const auto drawsBeforeDetail = state.outdoorDraws;
    std::array<Mat4, maxMotionNodes> transforms;
    sceneryVisibility.Query(frustum, state.sceneryCandidates);
    for (const auto index : state.sceneryCandidates)
    {
        const auto& draw = frame.exterior->geometry[index];
        Mat4 world = draw.world;
        Vec3 center = draw.center;
        float radius = draw.radius;
        if (draw.skinOffset)
        {
            world = Mat4::Identity();
            EvaluateMotion(*draw.motion, Mat4::Identity(), eye, state.animationElapsed, transforms);
            std::tie(center, radius) = SkinBounds(*draw.motion, transforms);
            // Retain the captured sphere as well if an exporter omitted bone bounds.
            radius = std::max(radius, draw.radius);
        }
        else if (draw.motion)
        {
            // Cull and sort the moving mesh at the same pose used to draw it.
            world = EvaluateRigid(*draw.motion, Mat4::Identity(), eye, state.animationElapsed);
            center = Transform(world, draw.motion->localCenter);
            radius = draw.motion->localRadius * UniformScale(world);
        }
        if (!frustum.Visible(center, radius))
        {
            continue;
        }
        if (!draw.motion && !draw.billboards.empty())
        {
            world = BillboardModel(draw.billboards, Mat4::Identity(), eye);
        }
        state.unowned += draw.owner == 0;
        const VisibleDraw visible{&draw, world, Distance2(center, eye)};
        if (draw.water)
        {
            water.push_back(&draw);
        }
        else if (draw.alphaBlend)
        {
            transparent.push_back(visible);
        }
        else if (draw.decal)
        {
            decals.push_back(visible);
        }
        else if (draw.distant)
        {
            distant.push_back(visible);
        }
        else
        {
            renderDraw(visible, transforms);
        }
    }
    // Restore a deferred skin palette at the pose used for culling.
    const auto renderDeferred = [&](const VisibleDraw& visible)
    {
        if (visible.draw->skinOffset)
        {
            const auto& motion = *visible.draw->motion;
            EvaluateMotion(motion, Mat4::Identity(), eye, state.animationElapsed, transforms);
        }
        renderDraw(visible, transforms);
    };
    if (!distant.empty())
    {
        auto* detailDepth = state.outdoorDraws > drawsBeforeDetail ? gpu.CopySceneryDepth() : nullptr;
        if (detailDepth)
        {
            gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
            gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
            gpu.context->PSSetShaderResources(6, 1, &detailDepth);
            gpu.context->PSSetShader(gpu.lodScenePS.Get(), nullptr, 0);
        }
        for (const auto& visible : distant)
        {
            renderDeferred(visible);
        }
        if (detailDepth)
        {
            ID3D11ShaderResourceView* empty = nullptr;
            gpu.context->PSSetShaderResources(6, 1, &empty);
        }
    }
    if (!bindings.Upload(state.params))
    {
        return false;
    }
    gpu.DrawExteriorSky();
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    // Draw coplanar overlays after their bases, using read-only reversed depth.
    // Preserve source alpha blending for decals that also opt into that pass.
    for (const auto& visible : decals)
    {
        renderDeferred(visible);
    }
    if (!water.empty())
    {
        RenderWater(state, water);
    }
    std::stable_sort(transparent.begin(), transparent.end(),
                     [](const auto& a, const auto& b) { return a.distance > b.distance; });
    for (const auto& visible : transparent)
    {
        if (!bindings.BlendSurface(*visible.draw))
        {
            continue;
        }
        renderDeferred(visible);
    }
    return true;
}

// Shade water against a terrain-depth copy while testing and updating exterior depth.
void RenderPipeline::RenderWater(FrameState& state, const std::vector<const Draw*>& water)
{
    auto* terrainDepth = gpu.CopySceneryDepth();
    gpu.context->RSSetState(gpu.windowRaster.Get());
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
    gpu.context->PSSetShaderResources(6, 1, &terrainDepth);
    gpu.context->PSSetShader(gpu.waterPS.Get(), nullptr, 0);
    // Use high-detail geometry over shared LOD borders.
    for (bool distant : {true, false})
    {
        for (const auto* draw : water)
        {
            if (draw->distant == distant &&
                bindings.PrepareWater(*draw, state.portal * draw->world, state.params, state.animationElapsed))
            {
                bindings.DrawRanges(*draw);
                ++state.waterDraws;
            }
        }
    }
    ID3D11ShaderResourceView* empty = nullptr;
    gpu.context->PSSetShaderResources(6, 1, &empty);
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthRead.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
}
// Keep each pane's weather volume stable and restrict its particles to its own samples.
void RenderPipeline::RenderWeather(FrameState& state, const Frame& frame, const Draw& pane, WindowRenderRect bounds)
{
    gpu.context->RSSetState(gpu.windowRaster.Get());
    const auto scissor = ExteriorScissor(bounds);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->IASetInputLayout(nullptr);
    gpu.context->VSSetShader(gpu.particleVS.Get(), nullptr, 0);
    gpu.context->PSSetShader(gpu.particlePS.Get(), nullptr, 0);
    gpu.context->OMSetBlendState(gpu.blend.Get(), nullptr, 0xffffffff);
    auto* entryPlanes = gpu.entrySRV.Get();
    gpu.context->PSSetShaderResources(7, 1, &entryPlanes);
    state.params.model = state.portal;
    const auto openingCenter = pane.center;
    state.params.particleCenter = {openingCenter.x, openingCenter.y, openingCenter.z, 0};
    for (const auto& layer : frame.particles)
    {
        if (!layer.texture || !layer.count)
        {
            continue;
        }
        state.params.particleShape = layer.shape;
        state.params.particleAtlas = layer.atlas;
        state.params.particleVolume = layer.volume;
        state.params.particleVelocity = layer.motion;
        // Keep weather around the openings even when the camera is deep in a room.
        // Preserve authored particle size and density when expanding their volume.
        state.params.particleVolume.x = std::min(
            32768.f, std::max(layer.volume.x, 2 * pane.radius * state.params.quality.z + layer.volume.x));
        const float volumeRatio = state.params.particleVolume.x / layer.volume.x;
        const unsigned count =
            static_cast<unsigned>(std::min(8192.f, layer.count * volumeRatio * volumeRatio * volumeRatio));
        // Reduce in double precision so long sessions never wrap or lose flake motion.
        const auto offset = [&](float speed)
        { return static_cast<float>(std::fmod(state.animationTime * speed, state.params.particleVolume.x)); };
        state.params.particleMotion = {
            offset(layer.motion.x), offset(layer.motion.y), offset(layer.motion.z),
            static_cast<float>(std::fmod(state.animationTime * layer.motion.w, 6.283185307179586))};
        auto* texture = layer.texture.Get();
        gpu.context->PSSetShaderResources(0, 1, &texture);
        auto* sampling = gpu.screenSampler.Get();
        gpu.context->PSSetSamplers(0, 1, &sampling);
        if (bindings.Upload(state.params))
        {
            gpu.context->DrawInstanced(6, count, 0, 0);
            state.weatherParticles += count;
        }
    }
}
// Composite the glass using one set of scene bindings and each pane's own parameters.
void RenderPipeline::CompositeGlass(FrameState& state, const SceneView& scene, const SceneCamera& camera,
                                    std::span<const MappedWindow> windows, std::span<const WindowPassPane> panes)
{
    gpu.context->VSSetShader(gpu.vertex.Get(), nullptr, 0);
    auto glassParams = state.params;
    glassParams.exteriorDepth.y = 0;
    gpu.context->RSSetState(gpu.windowRaster.Get());
    // The private targets stay allocated at full size across dynamic-resolution changes.
    const auto& color = state.color;
    const D3D11_VIEWPORT viewport{float(color.x), 0, float(color.width), float(color.height), 0, 1};
    gpu.context->RSSetViewports(1, &viewport);
    glassParams.viewport.x = 1.f / color.width;
    glassParams.viewport.y = 1.f / color.height;
    glassParams.sceneOriginX = float(color.x);
    auto* target = scene.color;
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->OMSetBlendState(gpu.glassBlend.Get(), nullptr, 0xffffffff);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.glassPS.Get(), nullptr, 0);
    ID3D11ShaderResourceView* resources[]{gpu.sceneSRV.Get(), scene.depth};
    gpu.context->PSSetShaderResources(1, 2, resources);
    auto* outdoorDepth = gpu.depthSRV.Get();
    gpu.context->PSSetShaderResources(6, 1, &outdoorDepth);
    ApplyGlassProjection(glassParams, camera.glassView, state.inverseGlassView, camera.glassOrigin);

    for (const auto& pane : panes)
    {
        const auto& rect = pane.bounds;
        const D3D11_RECT bounds{
            LONG(color.x) + rect.left * LONG(color.width) / LONG(gpu.width),
            rect.top * LONG(color.height) / LONG(gpu.height),
            LONG(color.x) + (rect.right * LONG(color.width) + LONG(gpu.width) - 1) / LONG(gpu.width),
            (rect.bottom * LONG(color.height) + LONG(gpu.height) - 1) / LONG(gpu.height)};
        gpu.context->RSSetScissorRects(1, &bounds);
        const auto& window = windows[pane.index];
        const auto& draw = window.pane;
        const auto relativeAperture = Vec3{window.apertureCenter.x, window.apertureCenter.y,
                                           window.apertureCenter.z} - camera.glassOrigin;
        glassParams.apertureCenter = {relativeAperture.x, relativeAperture.y, relativeAperture.z,
                                       window.apertureCenter.w};
        glassParams.apertureRight = window.apertureRight;
        glassParams.stainedGlass.y = pane.opacity;
        glassParams.stainedGlass.z = state.probing ? 1.f : 0.f;
        if (!bindings.PrepareDraw(draw, CameraRelativeModel(draw.world, camera.glassOrigin), glassParams,
                                  state.animationElapsed, DrawCoverage::Aperture))
        {
            continue;
        }
        if (state.occlusion)
        {
            state.occlusion->Measure(*gpu.device.Get(), *gpu.context.Get(), window.revealId,
                                     [&] { bindings.DrawRanges(draw); });
        }
        else if (state.measureReplayWindows)
        {
            replayWindow.Measure(gpu, {draw.center, state.portal}, [&] { bindings.DrawRanges(draw); });
        }
        else
        {
            bindings.DrawRanges(draw);
        }
        if (!state.probing)
        {
            ++state.paneDraws;
        }
    }
}
// Record per-room draw counts and the camera position for diagnostics.
void RenderPipeline::LogFrame(const FrameState& state, const Frame& frame, const SceneCamera& camera)
{
    if (state.replay && state.replayWindow && state.outdoorDraws && !replayCaptured)
    {
        if (const auto directory = SKSE::log::log_directory())
        {
            const auto path = *directory / "Windowsill.scenery";
            auto content = state.replay->Finish();
            spdlog::info("Scenery replay queued: {} bytes, {} windows, {}", content.size(),
                         state.replayWindow, path.string());
            replayWrite = ProcessLifetime<SceneryReplayWriter>().Submit(path, std::move(content));
            replayCaptured = true;
        }
    }
    if (loggedCell != frame.cell)
    {
        loggedCell = frame.cell;
        if (state.logScenery)
        {
            LogSceneryDiagnostics("render", {state.diagnosedScenery.begin(), state.diagnosedScenery.end()});
        }
        spdlog::info(
            "Composite {:08X}: {} exterior passes, {} exterior draws ({} distant LOD), {} pane draws; {} unowned; "
            "scenery clipped at exterior facade",
            frame.cell, state.sceneryPasses, state.outdoorDraws, state.distantDraws, state.paneDraws, state.unowned);
        spdlog::info("Exterior depth: reversed D32, near={:.2f}, infinite far; room depth={}, far={:.0f}; "
                     "scene viewport={}x{}; reconstructed world jitter={}",
                     state.params.exteriorDepth.x, camera.reversedRoomDepth ? "reversed" : "conventional",
                     camera.farPlane,
                     state.color.width, state.color.height, camera.reconstructedJitter);
        spdlog::info("Exterior layers: {} source-flagged decals; {} weather-record sprite particles; {} "
                     "animated effect surfaces; {} camera-facing surfaces; {} retained animated meshes; "
                     "{} visible water draws",
                     state.decalDraws, state.weatherParticles,
                     std::count_if(frame.exterior->geometry.begin(), frame.exterior->geometry.end(),
                                   [](const Draw& d) { return !d.animation.empty(); }),
                     std::count_if(frame.exterior->geometry.begin(), frame.exterior->geometry.end(),
                                   [](const Draw& d) { return !d.billboards.empty(); }),
                     std::count_if(frame.exterior->geometry.begin(), frame.exterior->geometry.end(),
                                   [](const Draw& d) { return d.motion != nullptr; }), state.waterDraws);
    }
}
} // namespace ws
