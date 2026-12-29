// Build, publish, and blend bounded batches of exterior shadow casters.
#include "rendering/ShadowPass.h"
#include "rendering/D3DHelpers.h"

namespace ws
{
// Allocate the completed, previous, and pending shadow maps.
bool ShadowPass::Initialize(ID3D11Device* device)
{
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = sd.Height = shadowResolution;
    sd.MipLevels = sd.ArraySize = sd.SampleDesc.Count = 1;
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC shadowDepth{};
    shadowDepth.Format = DXGI_FORMAT_D32_FLOAT;
    shadowDepth.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC shadowView{};
    shadowView.Format = DXGI_FORMAT_R32_FLOAT;
    shadowView.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    shadowView.Texture2D.MipLevels = 1;
    if (!Check(device->CreateTexture2D(&sd, nullptr, &shadowTexture), "Exterior shadow map") ||
        !Check(device->CreateDepthStencilView(shadowTexture.Get(), &shadowDepth, &shadowDSV), "Shadow DSV") ||
        !Check(device->CreateShaderResourceView(shadowTexture.Get(), &shadowView, &shadowSRV),
               "Shadow SRV") ||
        !Check(device->CreateTexture2D(&sd, nullptr, &pendingShadowTexture), "Pending exterior shadow map") ||
        !Check(device->CreateDepthStencilView(pendingShadowTexture.Get(), &shadowDepth, &pendingShadowDSV),
               "Pending shadow DSV") ||
        !Check(device->CreateShaderResourceView(pendingShadowTexture.Get(), &shadowView, &pendingShadowSRV),
               "Pending shadow SRV") ||
        !Check(device->CreateTexture2D(&sd, nullptr, &previousShadowTexture),
               "Previous exterior shadow map") ||
        !Check(device->CreateDepthStencilView(previousShadowTexture.Get(), &shadowDepth, &previousShadowDSV),
               "Previous shadow DSV") ||
        !Check(device->CreateShaderResourceView(previousShadowTexture.Get(), &shadowView, &previousShadowSRV),
               "Previous shadow SRV"))
    {
        return false;
    }
    return true;
}
// Schedule shadow updates and bind the two completed maps for lighting.
bool ShadowPass::Render(const std::shared_ptr<const Frame>& packet, RenderDevice& gpu, DrawBindings& bindings,
                        RenderParams& params, const D3D11_VIEWPORT& viewport, double animationElapsed)
{
    // Build into a spare map over bounded batches. Interpolate the two completed
    // maps every Present; never expose partially drawn shadows.
    const Vec3 light{params.lightDirection.x, params.lightDirection.y, params.lightDirection.z};
    const float lightLength = std::sqrt(Distance2(light, {}));
    if (!std::isfinite(lightLength) || lightLength < 0.001f)
    {
        return false;
    }
    const Float4 normalizedLight{light.x / lightLength, light.y / lightLength, light.z / lightLength, 0};
    const auto shadowNow = std::chrono::steady_clock::now();
    const float shadowMix =
        ShadowBlend(std::chrono::duration<float>(shadowNow - shadowPublished).count(), shadowBlendSeconds);
    const bool sameShadowScene = shadowCell == packet->cell && shadowSnapshot.lock() == packet->exterior &&
                                 std::memcmp(&shadowPortal, &packet->portal, sizeof(Mat4)) == 0;
    if (pendingShadowFrame &&
        (pendingShadowFrame->cell != packet->cell || pendingShadowFrame->exterior != packet->exterior ||
         std::memcmp(&pendingShadowFrame->portal, &packet->portal, sizeof(Mat4)) != 0 ||
         std::abs(std::remainder(pendingShadowFrame->environment.hour - packet->environment.hour, 24.f)) >
             0.25f))
    {
        pendingShadowFrame.reset();
    }
    if (!pendingShadowFrame &&
        (!sameShadowScene || ShadowLightChanged({shadowLight.x, shadowLight.y, shadowLight.z},
                                                {normalizedLight.x, normalizedLight.y, normalizedLight.z})))
    {
        const float radius = packet->exterior->captureRadius * packet->interiorScale;
        pendingShadowView = DirectionalShadowView(Transform(packet->portal, packet->exterior->origin),
                                                  normalizedLight, radius, shadowResolution);
        pendingShadowFrame = packet;
        pendingShadowLight = normalizedLight;
        shadowCursor = {};
        pendingShadowComplete = false;
        gpu.context->ClearDepthStencilView(pendingShadowDSV.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    }
    if (pendingShadowFrame && !pendingShadowComplete)
    {
        RenderPendingBatch(*packet, gpu, bindings, params, viewport, animationElapsed);
    }
    // Preserve the blend source until interpolation has finished.
    const bool publish = pendingShadowFrame && pendingShadowComplete && (!sameShadowScene || shadowMix >= 1);
    if (publish)
    {
        PublishCompleted(sameShadowScene, shadowNow);
    }
    params.shadowView = cachedShadowView;
    params.shadow.x = sameShadowScene || publish ? 1.f : 0.f;
    params.shadow.y = 1.f / shadowResolution;
    params.shadow.z = 0.00004f;
    params.previousShadowView = previousShadowView;
    params.shadowBlend =
        shadowHasPrevious ? ShadowBlend(std::chrono::duration<float>(shadowNow - shadowPublished).count(),
                                        shadowBlendSeconds)
                          : 1.f;
    // Unbind the depth target before exposing it as a shader resource.
    gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    auto* shadowMap = shadowSRV.Get();
    gpu.context->PSSetShaderResources(12, 1, &shadowMap);
    auto* previousShadowMap = previousShadowSRV.Get();
    gpu.context->PSSetShaderResources(15, 1, &previousShadowMap);
    return true;
}
// Submit the next bounded set of stationary shadow casters.
void ShadowPass::RenderPendingBatch(const Frame& frame, RenderDevice& gpu, DrawBindings& bindings,
                                    RenderParams& params, const D3D11_VIEWPORT& viewport,
                                    double animationElapsed)
{

    const auto started = std::chrono::steady_clock::now();
    const Mat4 cameraView = params.view;
    params.view = pendingShadowView;
    params.terrainCoverage = pendingShadowFrame->exterior->terrainCoverage;
    const SphereFrustum casterFrustum(pendingShadowView * pendingShadowFrame->portal);
    D3D11_VIEWPORT shadowViewport{0, 0, float(shadowResolution), float(shadowResolution), 0, 1};
    gpu.context->RSSetViewports(1, &shadowViewport);
    gpu.context->OMSetRenderTargets(0, nullptr, pendingShadowDSV.Get());
    gpu.context->OMSetDepthStencilState(gpu.depthWrite.Get(), 0);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, 0xffffffff);
    gpu.context->PSSetShader(gpu.shadowPS.Get(), nullptr, 0);
    pendingShadowComplete = RenderShadowBatch(
        pendingShadowFrame->exterior->geometry, shadowCursor,
        [&](const Draw& draw)
        {
            if (draw.alphaBlend || draw.decal || draw.water || draw.motion || !draw.billboards.empty() ||
                !casterFrustum.Visible(draw.center, draw.radius))
            {
                return false;
            }
            params.hostClipping.x = ClipHostProxy(draw.objectLODProxy, frame.hostVolume.valid) ? 1.f : 0.f;
            return bindings.PrepareDraw(draw, pendingShadowFrame->portal * draw.world, params,
                                        animationElapsed);
        },
        [&](const IndexRange& range) { gpu.context->DrawIndexed(range.count, range.first, 0); },
        [&] { return std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(2); });
    gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    params.view = cameraView;
    params.hostClipping = {};
    gpu.context->RSSetViewports(1, &viewport);
}
// Rotate shadow allocations and update the blend interval.
void ShadowPass::PublishCompleted(bool sameShadowScene, std::chrono::steady_clock::time_point shadowNow)
{

    previousShadowTexture.Swap(shadowTexture);
    previousShadowDSV.Swap(shadowDSV);
    previousShadowSRV.Swap(shadowSRV);
    shadowTexture.Swap(pendingShadowTexture);
    shadowDSV.Swap(pendingShadowDSV);
    shadowSRV.Swap(pendingShadowSRV);
    previousShadowView = cachedShadowView;
    cachedShadowView = pendingShadowView;
    shadowLight = pendingShadowLight;
    shadowSnapshot = pendingShadowFrame->exterior;
    shadowCell = pendingShadowFrame->cell;
    shadowPortal = pendingShadowFrame->portal;
    pendingShadowFrame.reset();
    // Match the interpolation to the generation cadence, evaluated at Present
    // frequency, not at the 10 Hz game-thread environment sampling frequency.
    shadowBlendSeconds =
        sameShadowScene
            ? ShadowBlendDuration(std::chrono::duration<float>(shadowNow - shadowPublished).count())
            : 0.1f;
    shadowPublished = shadowNow;
    shadowHasPrevious = sameShadowScene;
}
} // namespace ws
