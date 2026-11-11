// Schedule aperture preparation and the passes that render the exterior through windows.
#include "rendering/RenderPipeline.h"
#include "rendering/ProjectionPolicy.h"
#include "rendering/PipelineStateGuard.h"

namespace ws
{
// Render the captured room and its mapped windows in isolated D3D state.
void RenderPipeline::Render(IDXGISwapChain* swap, const std::shared_ptr<const Frame>& packet,
                            RE::NiCamera& camera, ID3D11ShaderResourceView* gameDepth, double animationTime,
                            const std::optional<GlassSettings>& glassPreview)
{
    if (failed)
    {
        return;
    }
    if (!gpu.device)
    {
        if (!gpu.Initialize(swap, settings) || !shadows.Initialize(gpu.device.Get()))
        {
            failed = true;
            return;
        }
        spdlog::info("D3D11 renderer initialized: triple-buffered 4096-square shadows (192 MiB), bounded "
                     "batches, {}x anisotropic surfaces; SDR composition at Present",
                     settings.anisotropy);
    }
    ComPtr<ID3D11Device> currentDevice;
    if (FAILED(swap->GetDevice(IID_PPV_ARGS(&currentDevice))) || currentDevice.Get() != gpu.device.Get())
    {
        return;
    }
    if (!gpu.Resize(swap, settings.exteriorSampleScale))
    {
        return;
    }
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> backRTV;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back))) ||
        FAILED(gpu.device->CreateRenderTargetView(back.Get(), nullptr, &backRTV)))
    {
        return;
    }
    PipelineStateGuard guard(gpu.context1.Get(), gpu.isolatedState.Get());
    gpu.context->ClearState();
    const auto& windows = windowMapping.Update(*packet, gpu, bindings);
    if (windows.empty())
    {
        return;
    }
    const auto& glass = glassPreview ? *glassPreview : settings.glass;
    FrameState state;
    state.viewport = {0, 0, static_cast<float>(gpu.width), static_cast<float>(gpu.height), 0, 1};
    BindPipeline(state);
    if (!PrepareFrame(state, *packet, camera, *back.Get(), animationTime, glass))
    {
        return;
    }
    if (!shadows.Render(packet, gpu, bindings, settings, state.params, state.viewport,
                        state.animationElapsed))
    {
        return;
    }
    const auto baseline = state.params;
    const SphereFrustum roomFrustum(baseline.view);
    state.visiblePanes.clear();
    for (const auto& window : windows)
    {
        if (!roomFrustum.Visible(window.pane.center, window.pane.radius))
        {
            continue;
        }
        state.params = baseline;
        state.params.exteriorDepth.z = 1;
        state.params.revealView = window.revealView;
        state.params.revealPlane = window.revealPlane;
        state.portal = window.portal;
        // Shadows are built once in the common door coordinate system. Sample
        // that same exterior light-space from each independently mapped view.
        if (!AlignWindowParameters(state.params, packet->portal, window.portal))
        {
            continue;
        }
        state.exteriorClip =
            ExteriorDepthProjection(state.params.view, state.params.exteriorDepth.x) * window.portal;
        state.visiblePanes = {&window.pane};
        // A conservative projected sphere bounds all the split pane's vertices.
        // Keep a full target rectangle if it crosses the camera's near plane.
        state.bounds = {0, 0, LONG(gpu.width), LONG(gpu.height)};
        float left = float(gpu.width), top = float(gpu.height), right = 0, bottom = 0;
        bool crossesEye = false;
        for (unsigned corner = 0; corner < 8; ++corner)
        {
            const auto center = window.pane.center;
            const float r = window.pane.radius;
            const Vec3 p{center.x + (corner & 1 ? r : -r), center.y + (corner & 2 ? r : -r),
                         center.z + (corner & 4 ? r : -r)};
            const auto clip = Transform(state.params.view, p);
            const auto& w = state.params.view.m[3];
            const float depth = w[0] * p.x + w[1] * p.y + w[2] * p.z + w[3];
            if (depth <= .001f)
            {
                crossesEye = true;
                break;
            }
            const float x = (clip.x / depth * .5f + .5f) * gpu.width;
            const float y = (-clip.y / depth * .5f + .5f) * gpu.height;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
        const float padding = std::ceil(glass.distortionPixels) + 2;
        if (!crossesEye)
        {
            state.bounds = {LONG(std::clamp(std::floor(left) - padding, 0.f, float(gpu.width))),
                            LONG(std::clamp(std::floor(top) - padding, 0.f, float(gpu.height))),
                            LONG(std::clamp(std::ceil(right) + padding, 0.f, float(gpu.width))),
                            LONG(std::clamp(std::ceil(bottom) + padding, 0.f, float(gpu.height)))};
        }
        if (state.bounds.left >= state.bounds.right || state.bounds.top >= state.bounds.bottom)
        {
            continue;
        }
        state.exteriorClip =
            CropWindowClip(state.exteriorClip, 2.f * state.bounds.left / gpu.width - 1,
                           1 - 2.f * state.bounds.bottom / gpu.height,
                           2.f * state.bounds.right / gpu.width - 1, 1 - 2.f * state.bounds.top / gpu.height);
        BindPipeline(state);
        gpu.context->RSSetState(gpu.windowRaster.Get());
        // Previous glass sampling must be unbound before the targets are reused.
        ID3D11ShaderResourceView* empty = nullptr;
        for (unsigned slot : {1u, 6u, 7u, 16u})
        {
            gpu.context->PSSetShaderResources(slot, 1, &empty);
        }
        RenderEntryPlanes(state, *packet, gameDepth);
        if (!RenderSky(state, *packet))
        {
            return;
        }
        RenderScenery(state, *packet, gameDepth);
        RenderWeather(state, *packet);
        CompositeGlass(state, gameDepth, backRTV.Get());
    }
    LogFrame(state, *packet, camera);
}

// Initialize the camera, exterior projection, and lighting constants.
bool RenderPipeline::PrepareFrame(FrameState& state, const Frame& frame, RE::NiCamera& camera,
                                  ID3D11Texture2D& back, double animationTime, const GlassSettings& glass)
{
    state.animationTime = animationTime;
    state.portal = frame.portal;
    state.bounds = {0, 0, LONG(gpu.width), LONG(gpu.height)};
    state.animationElapsed = animationTime - frame.exterior->animationTime;
    std::memcpy(state.params.view.m, camera.GetRuntimeData().worldToCam, sizeof(state.params.view.m));
    const auto& frustum = camera.GetRuntimeData2().viewFrustum;
    Mat4 presentation{};
    state.stableCamera =
        !frustum.bOrtho && StablePresentationProjection(state.params.view, frustum.fLeft, frustum.fRight,
                                                        frustum.fBottom, frustum.fTop, presentation);
    if (state.stableCamera)
    {
        state.params.view = presentation;
    }
    if (auto* graphics = RE::BSGraphics::State::GetSingleton())
    {
        // The main depth buffer is still jittered, even though presentation is
        // stable. Query its shifted pixel instead of moving the exterior image.
        state.params.depthJitter = {SafeFloat(graphics->projectionPosScaleX, 0, -0.01f, 0.01f) * 0.5f,
                                    SafeFloat(graphics->projectionPosScaleY, 0, -0.01f, 0.01f) * -0.5f, 0, 0};
    }
    if (!Inverse(state.params.view, state.params.inverseView) ||
        !Inverse(frame.portal, state.params.skyBasis))
    {
        return false;
    }
    state.params.hostVolume = frame.hostVolume.worldToBox * state.params.skyBasis;

    for (const auto& pane : frame.panes)
    {
        if (SphereVisible(state.params.view, pane.center, pane.radius))
        {
            state.visiblePanes.push_back(&pane);
        }
    }
    if (state.visiblePanes.empty())
    {
        return false;
    }
    state.params.exteriorDepth.x = SafeFloat(camera.GetNearPlane(), 5, 0.1f, 128);
    state.exteriorClip =
        ExteriorDepthProjection(state.params.view, state.params.exteriorDepth.x) * frame.portal;
    state.params.settings = {settings.brightness, glass.tint, glass.reflection, glass.distortionPixels};
    state.params.viewport = {1.0f / gpu.width, 1.0f / gpu.height, settings.depthTolerance, 0};
    state.params.camera = {camera.world.translate.x, camera.world.translate.y, camera.world.translate.z,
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
    D3D11_TEXTURE2D_DESC outputDesc{};
    back.GetDesc(&outputDesc);
    state.params.quality = {static_cast<float>(settings.debugView), 0, 1 / settings.interiorScale,
                            outputDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                    outputDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
                                ? 1.0f
                                : 0.0f};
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
// Mark visible glass in the entry plane and reveal buffers.
void RenderPipeline::RenderEntryPlanes(FrameState& state, const Frame& frame,
                                       ID3D11ShaderResourceView* gameDepth)
{
    const float noOpening[4]{};
    gpu.context->ClearRenderTargetView(gpu.entryRTV.Get(), noOpening);
    auto* target = gpu.entryRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, 0xffffffff);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.entryPS.Get(), nullptr, 0);
    gpu.context->PSSetShaderResources(2, 1, &gameDepth);
    // Entry planes also bound weather for matched windows without host OBND.
    {
        for (const auto* pane : state.visiblePanes)
        {
            if ((pane->autoAperture || pane->aperture < settings.apertures.size()) &&
                bindings.PrepareDraw(*pane, pane->world, state.params, state.animationElapsed))
            {
                bindings.DrawRanges(*pane);
            }
        }
    }
    // A separate R8 atlas anchors the orthogonal shell reveal to the pane,
    // independent of perspective, camera movement and display resolution.
    const auto savedView = state.params.view;
    state.params.view = state.params.revealView;
    state.params.exteriorDepth.w = 1;
    D3D11_VIEWPORT atlasViewport{0, 0, float(gpu.revealSize), float(gpu.revealSize), 0, 1};
    const D3D11_RECT atlasBounds{0, 0, LONG(gpu.revealSize), LONG(gpu.revealSize)};
    gpu.context->RSSetViewports(1, &atlasViewport);
    gpu.context->RSSetScissorRects(1, &atlasBounds);
    target = gpu.revealRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->ClearRenderTargetView(target, noOpening);
    for (const auto* pane : state.visiblePanes)
    {
        if ((pane->autoAperture || pane->aperture < settings.apertures.size()) &&
            bindings.PrepareDraw(*pane, pane->world, state.params, state.animationElapsed))
        {
            bindings.DrawRanges(*pane);
        }
    }
    state.params.view = savedView;
    state.params.exteriorDepth.w = 0;
    gpu.context->RSSetViewports(1, &state.viewport);
    gpu.context->RSSetScissorRects(1, &state.bounds);
}
// Draw the captured sky into the exterior target.
bool RenderPipeline::RenderSky(FrameState& state, const Frame& frame)
{
    gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, 0xffffffff);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    auto* entryPlanes = gpu.entrySRV.Get();
    gpu.context->PSSetShaderResources(7, 1, &entryPlanes);
    auto* reveal = gpu.revealSRV.Get();
    gpu.context->PSSetShaderResources(16, 1, &reveal);
    D3D11_VIEWPORT sceneViewport{0, 0, float(gpu.sceneWidth), float(gpu.sceneHeight), 0, 1};
    gpu.context->RSSetViewports(1, &sceneViewport);
    const D3D11_RECT bounds{state.bounds.left * LONG(gpu.sceneWidth / gpu.width),
                            state.bounds.top * LONG(gpu.sceneHeight / gpu.height),
                            state.bounds.right * LONG(gpu.sceneWidth / gpu.width),
                            state.bounds.bottom * LONG(gpu.sceneHeight / gpu.height)};
    gpu.context->RSSetScissorRects(1, &bounds);
    state.params.viewport.x = 1.f / gpu.sceneWidth;
    state.params.viewport.y = 1.f / gpu.sceneHeight;
    gpu.context->IASetInputLayout(nullptr);
    gpu.context->VSSetShader(gpu.skyVS.Get(), nullptr, 0);
    gpu.context->PSSetShader(gpu.skyPS.Get(), nullptr, 0);
    if (!bindings.Upload(state.params))
    {
        return false;
    }
    gpu.context->Draw(3, 0);
    return true;
}
// Draw the retained outdoor geometry behind the window.
void RenderPipeline::RenderScenery(FrameState& state, const Frame& frame, ID3D11ShaderResourceView* gameDepth)
{
    state.params.exteriorDepth.y = 1;
    gpu.context->VSSetShader(gpu.vertex.Get(), nullptr, 0);
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    // ScenePS clips against the geometric opening; room visibility is applied
    // once during final composition, after the exterior spatial samples resolve.
    gpu.context->PSSetShaderResources(2, 1, &gameDepth);
    auto renderDraw = [&](const Draw& draw)
    {
        gpu.context->RSSetState(draw.decal ? gpu.decalWindowRaster.Get() : gpu.windowRaster.Get());
        state.params.hostClipping.x =
            ClipHostProxy(draw.objectLODProxy, frame.hostVolume.valid) ? 1.0f : 0.0f;
        state.params.hostClipping.y =
            ClipHostReveal(frame.host && (draw.owner == frame.host ||
                                          std::find(frame.hostOwners.begin(), frame.hostOwners.end(),
                                                    draw.owner) != frame.hostOwners.end()),
                           draw.objectLODProxy, draw.landscape,
                           draw.alphaBlend || draw.surface.x >= 0 || draw.surface.z < 1,
                           frame.hostVolume.valid, settings.windowRevealDepth)
                ? 1.f
                : 0.f;
        state.params.hostClipping.z = settings.windowRevealDepth;
        state.params.hostClipping.w = 1;
        const auto model =
            draw.billboards.empty()
                ? state.portal * draw.world
                : BillboardModel(draw.billboards, state.portal,
                                 {state.params.camera.x, state.params.camera.y, state.params.camera.z});
        if (bindings.PrepareDraw(draw, model, state.params, state.animationElapsed))
        {
            bindings.DrawRanges(draw);
            ++state.outdoorDraws;
            state.distantDraws += draw.distant;
            state.proxyDraws += state.params.hostClipping.x > 0;
            state.revealDraws += state.params.hostClipping.y > 0;
            state.decalDraws += draw.decal;
        }
    };
    const SphereFrustum frustum(state.exteriorClip);
    const Vec3 eye{state.params.camera.x, state.params.camera.y, state.params.camera.z};
    std::vector<std::pair<float, const Draw*>> transparent;
    std::vector<const Draw*> decals;
    for (const auto& draw : frame.exterior->geometry)
    {
        if (!frustum.Visible(draw.center, draw.radius))
        {
            continue;
        }
        state.unowned += draw.owner == 0;
        if (draw.alphaBlend)
        {
            transparent.emplace_back(Distance2(Transform(state.portal, draw.center), eye), &draw);
        }
        else if (draw.decal)
        {
            decals.push_back(&draw);
        }
        else
        {
            renderDraw(draw);
        }
    }
    // Draw coplanar overlays after their bases, using read-only reversed depth.
    // Preserve source alpha blending for decals that also opt into that pass.
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthRead.Get(), 0);
    for (const auto* draw : decals)
    {
        renderDraw(*draw);
    }
    std::stable_sort(transparent.begin(), transparent.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& visible : transparent)
    {
        const auto* draw = visible.second;
        if (!bindings.BlendSurface(*draw))
        {
            continue;
        }
        renderDraw(*draw);
    }
}
// Composite outdoor weather particles into the exterior target.
void RenderPipeline::RenderWeather(FrameState& state, const Frame& frame)
{
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->IASetInputLayout(nullptr);
    gpu.context->VSSetShader(gpu.particleVS.Get(), nullptr, 0);
    gpu.context->PSSetShader(gpu.particlePS.Get(), nullptr, 0);
    gpu.context->OMSetBlendState(gpu.blend.Get(), nullptr, 0xffffffff);
    state.params.model = state.portal;
    Vec3 openingCenter{};
    for (const auto* pane : state.visiblePanes)
    {
        openingCenter.x += pane->center.x;
        openingCenter.y += pane->center.y;
        openingCenter.z += pane->center.z;
    }
    const float paneCount = static_cast<float>(state.visiblePanes.size());
    openingCenter = {openingCenter.x / paneCount, openingCenter.y / paneCount, openingCenter.z / paneCount};
    float openingRadius = 0;
    for (const auto* pane : state.visiblePanes)
    {
        openingRadius =
            std::max(openingRadius, std::sqrt(Distance2(pane->center, openingCenter)) + pane->radius);
    }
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
            32768.f, std::max(layer.volume.x, 2 * openingRadius * state.params.quality.z + layer.volume.x));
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
// Composite the exterior and retained glazing onto the game back buffer.
void RenderPipeline::CompositeGlass(FrameState& state, ID3D11ShaderResourceView* gameDepth,
                                    ID3D11RenderTargetView* backRTV)
{
    gpu.context->VSSetShader(gpu.vertex.Get(), nullptr, 0);
    state.params.exteriorDepth.y = 0;
    gpu.context->RSSetState(gpu.windowRaster.Get());
    // A display pixel samples the center of its 2x2 exterior footprint. Bilinear
    // sampling averages those four samples immediately, including on camera cuts.
    gpu.context->RSSetViewports(1, &state.viewport);
    gpu.context->RSSetScissorRects(1, &state.bounds);
    state.params.viewport.x = 1.f / gpu.width;
    state.params.viewport.y = 1.f / gpu.height;
    auto* target = backRTV;
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->OMSetBlendState(gpu.blend.Get(), nullptr, 0xffffffff);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.glassPS.Get(), nullptr, 0);
    ID3D11ShaderResourceView* resources[]{gpu.sceneSRV.Get(), gameDepth};
    gpu.context->PSSetShaderResources(1, 2, resources);
    auto* outdoorDepth = gpu.depthSRV.Get();
    gpu.context->PSSetShaderResources(6, 1, &outdoorDepth);
    for (const auto* pane : state.visiblePanes)
    {
        if (bindings.PrepareDraw(*pane, pane->world, state.params, state.animationElapsed))
        {
            bindings.DrawRanges(*pane);
            ++state.paneDraws;
        }
    }
}
// Record per-room draw counts and the camera position for diagnostics.
void RenderPipeline::LogFrame(const FrameState& state, const Frame& frame, const RE::NiCamera& camera)
{
    if (loggedCell != frame.cell)
    {
        loggedCell = frame.cell;
        spdlog::info(
            "Composite {:08X}: {} exterior draws ({} distant LOD), {} pane draws; {} object-LOD draws "
            "eligible for host clipping; {} unowned; valid host bounds={}; {} opaque shell draws eligible "
            "for {:.0f}-unit aperture reveals; scenery and shadow casters remain two-sided",
            frame.cell, state.outdoorDraws, state.distantDraws, state.paneDraws, state.proxyDraws,
            state.unowned, frame.hostVolume.valid, state.revealDraws, settings.windowRevealDepth);
        spdlog::info("Exterior depth: reversed D32, near={:.2f}, infinite far; room far={:.0f}; stable "
                     "presentation projection={}; game-depth jitter=({:.3f},{:.3f}) display pixels",
                     state.params.exteriorDepth.x, camera.GetRuntimeData2().viewFrustum.fFar,
                     state.stableCamera, state.params.depthJitter.x * gpu.width,
                     state.params.depthJitter.y * gpu.height);
        spdlog::info("Exterior layers: {} source-flagged decals; {} weather-record sprite particles; {} "
                     "animated effect surfaces; {} camera-facing surfaces",
                     state.decalDraws, state.weatherParticles,
                     std::count_if(frame.exterior->geometry.begin(), frame.exterior->geometry.end(),
                                   [](const Draw& d) { return !d.animation.empty(); }),
                     std::count_if(frame.exterior->geometry.begin(), frame.exterior->geometry.end(),
                                   [](const Draw& d) { return !d.billboards.empty(); }));
    }
}
} // namespace ws
