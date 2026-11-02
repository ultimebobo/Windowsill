#include "TestSupport.h"
#include "CaptureBudget.h"
#include "DrawBindings.h"
#include "ShadowPass.h"
#include "PipelineStateGuard.h"
#include <iostream>
#include <stdexcept>

namespace
{
using namespace ws;

using test::Require;
void RequireD3D(HRESULT result)
{
    Require(SUCCEEDED(result), "D3D fixture setup failed");
}
ComPtr<ID3D11Buffer> MakeBuffer(ID3D11Device& device, unsigned bytes, unsigned binding)
{
    D3D11_BUFFER_DESC descriptor{};
    descriptor.ByteWidth = bytes;
    descriptor.BindFlags = binding;
    ComPtr<ID3D11Buffer> buffer;
    RequireD3D(device.CreateBuffer(&descriptor, nullptr, &buffer));
    return buffer;
}
Draw MakeDraw(ID3D11Device& device)
{
    Draw draw;
    draw.vertices = MakeBuffer(device, 72, D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeBuffer(device, 6, D3D11_BIND_INDEX_BUFFER);
    D3D11_TEXTURE2D_DESC descriptor{};
    descriptor.Width = descriptor.Height = 64;
    descriptor.MipLevels = descriptor.ArraySize = descriptor.SampleDesc.Count = 1;
    descriptor.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned> pixels(64 * 64, 0xffb0b0b0);
    D3D11_SUBRESOURCE_DATA initial{pixels.data(), 64 * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    RequireD3D(device.CreateTexture2D(&descriptor, &initial, &texture));
    RequireD3D(device.CreateShaderResourceView(texture.Get(), nullptr, &draw.diffuse));
    draw.fullPrecision = draw.hasUV = draw.hasColor = draw.hasVertexNormal = true;
    draw.stride = 24;
    draw.uvOffset = 12;
    draw.colorOffset = 16;
    draw.normalOffset = 20;
    draw.descriptor = 1;
    draw.world = Mat4::Identity();
    draw.count = 3;
    draw.ranges = {{0, 3}};
    draw.radius = 1;
    return draw;
}
RenderParams ReadConstants(RenderDevice& gpu)
{
    D3D11_BUFFER_DESC descriptor{};
    gpu.constants->GetDesc(&descriptor);
    descriptor.Usage = D3D11_USAGE_STAGING;
    descriptor.BindFlags = 0;
    descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging;
    RequireD3D(gpu.device->CreateBuffer(&descriptor, nullptr, &staging));
    gpu.context->CopyResource(staging.Get(), gpu.constants.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    RequireD3D(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    RenderParams result;
    std::memcpy(&result, mapped.pData, sizeof(result));
    gpu.context->Unmap(staging.Get(), 0);
    return result;
}
void CheckRetention(ID3D11Device& device)
{
    Config settings;
    settings.maxDraws = 4;
    settings.maxRetainedMiB = 1;
    auto draw = MakeDraw(device);
    // Aliasing within a draw and sharing between draws must both charge once.
    draw.normal = draw.diffuse;
    EffectCurve curve;
    curve.samples = {0, 1, 2};
    draw.animation.push_back(curve);
    draw.billboards.push_back({Mat4::Identity()});
    Snapshot snapshot;
    for (unsigned owner = 1; owner <= 5; ++owner)
    {
        draw.owner = owner;
        draw.distant = owner <= 2;
        snapshot.geometry.push_back(draw);
    }
    RetainWithinBudget(snapshot, settings);
    Require(snapshot.geometry.size() == 4, "draw limit changed");
    const unsigned expectedOwners[]{1, 3, 4, 5};
    for (unsigned index = 0; index < 4; ++index)
    {
        Require(snapshot.geometry[index].owner == expectedOwners[index], "skyline displaced local detail");
    }
    const auto perDraw = sizeof(EffectCurve) + 3 * sizeof(float) + sizeof(BillboardStep);
    Require(snapshot.retainedBytes == 72 + 6 + 64 * 64 * 4 + 4 * perDraw,
            "shared GPU resources or animation storage charged incorrectly");

    Snapshot overflow;
    auto oversized = draw;
    oversized.distant = false;
    oversized.owner = 10;
    oversized.vertices = MakeBuffer(device, 2 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    draw.owner = 11;
    draw.distant = false;
    overflow.geometry = {oversized, draw};
    RetainWithinBudget(overflow, settings);
    Require(overflow.geometry.size() == 1 && overflow.geometry.front().owner == 11,
            "an over-budget candidate prevented a smaller candidate from being retained");
    Require(overflow.retainedBytes == 72 + 6 + 64 * 64 * 4 + perDraw,
            "a rejected candidate consumed the resource budget");

    Snapshot spare;
    settings.maxDraws = 4;
    draw.animation.clear();
    draw.billboards.clear();
    draw.distant = true;
    spare.geometry = {draw, draw, draw};
    RetainWithinBudget(spare, settings);
    Require(spare.geometry.size() == 3, "spare capacity was not filled with remaining skyline");
}
void CheckBindings(RenderDevice& gpu, const Config& settings)
{
    DrawBindings bindings(gpu, settings);
    auto draw = MakeDraw(*gpu.device.Get());
    draw.uvTransform = {2, 3, 4, 5};
    EffectCurve opacity;
    opacity.variable = 5;
    opacity.cycle = 2;
    opacity.end = 1;
    opacity.samples = {0, 1};
    draw.animation = {opacity};
    RenderParams params{};
    params.view = Mat4::Identity();
    params.view.m[0][3] = 12;
    auto model = Mat4::Identity();
    model.m[1][3] = 37;
    Require(bindings.PrepareDraw(draw, model, params, 0.25), "material binding failed");
    const auto uploaded = ReadConstants(gpu);
    Require(uploaded.model.m[1][3] == 37 && uploaded.view.m[0][3] == 12,
            "draw preparation lost the model or frame camera");
    Require(uploaded.surface.z == 0.25f && uploaded.uvTransform.w == 5,
            "animation time or authored UVs were lost at the component boundary");
    Require(uploaded.viewport.w == 1 && uploaded.quality.y == 1, "vertex attribute flags were not uploaded");
    draw.sourceBlend = 15;
    Require(!bindings.BlendSurface(draw), "unsupported source blend must be rejected");
    draw.sourceBlend = 6;
    Require(bindings.BlendSurface(draw), "authored alpha blending was rejected");

    auto second = MakeDraw(*gpu.device.Get());
    draw.autoAperture = second.autoAperture = true;
    Require(!bindings.PrepareDraw(draw, model, params, 0), "pending mask replaced the original window");
    bindings.PrepareApertures({draw, second});
    Require(bindings.PrepareDraw(draw, model, params, 0), "first generated mask was not available");
    Require(!bindings.PrepareDraw(second, model, params, 0), "more than one mask was generated per frame");
    bindings.PrepareApertures({draw, second});
    Require(bindings.PrepareDraw(second, model, params, 0), "second frame did not generate the next mask");
    bindings.PrepareApertures({second});
    Require(!bindings.PrepareDraw(draw, model, params, 0), "unused mask retained its resources");
    bindings.ClearApertures();
    Require(!bindings.PrepareDraw(second, model, params, 0), "inactive scene did not clear texture masks");
}
void CheckContextRestoration(RenderDevice& gpu)
{
    gpu.context->OMSetBlendState(gpu.blend.Get(), nullptr, 0xffffffff);
    try
    {
        PipelineStateGuard guard(gpu.context1.Get(), gpu.isolatedState.Get());
        gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, 0xffffffff);
        auto* buffer = gpu.constants.Get();
        gpu.context->VSSetConstantBuffers(0, 1, &buffer);
        throw std::runtime_error("exercise exceptional exit");
    }
    catch (const std::runtime_error&)
    {
    }
    ComPtr<ID3D11BlendState> restored;
    gpu.context->OMGetBlendState(&restored, nullptr, nullptr);
    Require(restored == gpu.blend, "an exceptional render exit lost the host pipeline state");
    {
        PipelineStateGuard guard(gpu.context1.Get(), gpu.isolatedState.Get());
        ComPtr<ID3D11Buffer> retained;
        gpu.context->VSGetConstantBuffers(0, 1, &retained);
        Require(!retained, "idle compositor context retained captured resources");
    }
    gpu.context->ClearState();
}
void CheckShadows(RenderDevice& gpu, const Config& settings)
{
    ShadowPass shadows;
    Require(shadows.Initialize(gpu.device.Get()), "shadow resource initialization failed");
    DrawBindings bindings(gpu, settings);
    auto packet = std::make_shared<Frame>();
    packet->cell = 1;
    packet->exterior = std::make_shared<Snapshot>();
    RenderParams params{};
    params.view = Mat4::Identity();
    params.lightDirection = {0, 0, -1, 0};
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    Require(shadows.Render(packet, gpu, bindings, settings, params, viewport, 0), "shadow update failed");
    Require(params.shadow.x == 1 && params.shadowTransition.x == 1,
            "first completed generation was not published without interpolation");
    Require(params.view.m[0][0] == 1 && params.view.m[2][3] == 0,
            "shadow rendering changed the presentation camera");
    ComPtr<ID3D11ShaderResourceView> published;
    gpu.context->PSGetShaderResources(12, 1, &published);
    Require(published != nullptr, "completed shadow map was not exposed to the color pass");
    packet->cell = 2;
    Require(shadows.Render(packet, gpu, bindings, settings, params, viewport, 0), "scene switch failed");
    Require(params.shadow.x == 1 && params.shadowTransition.x == 1,
            "scene switch interpolated against another cell's shadows");
    gpu.context->ClearState();
}
} // namespace
int main()
{
    try
    {
        ComPtr<ID3D11Device> device;
        RequireD3D(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     &device, nullptr, nullptr));
        CheckRetention(*device.Get());
        ws::Config settings;
        ws::RenderDevice gpu;
        Require(gpu.Initialize(device.Get(), settings), "production GPU initialization failed");
        return test::Run({
            {"material bindings", [&] { CheckBindings(gpu, settings); }},
            {"shadow publication", [&] { CheckShadows(gpu, settings); }},
            {"context restoration", [&] { CheckContextRestoration(gpu); }},
        });
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
