// Check engine material layouts and replay captured terrain through production shaders on WARP.
#include "TestSupport.h"
#include "geometry/LandscapeMaterial.h"
#include "geometry/ShaderMaterialTextures.h"
#include "geometry/GeometryPolicy.h"
#include "geometry/VertexLayout.h"
#include "geometry/TerrainLOD.h"
#include "geometry/SceneryProbe.h"
#include "rendering/DrawBindings.h"
#include "rendering/SceneryReplay.h"
#include "rendering/SceneryReplayWindow.h"
#include "rendering/SceneryViewImage.h"
#include "scene/CaptureBudget.h"
#include "scene/SceneryDiagnostics.h"
#include <DirectXPackedVector.h>
#include <limits>

// Route CommonLib's engine cast to the CRT using separately named fixture classes.
extern "C" void* __cdecl __RTDynamicCast(void* object, long vfDelta, void* sourceType, void* targetType,
                                        int isReference) noexcept(false);

namespace
{
using namespace ws;
using test::Require;
struct TerrainVertex
{
    float x, y, z;
    std::uint16_t u, v;
    std::array<std::uint8_t, 8> weights{};
};
static_assert(sizeof(TerrainVertex) == 24);
struct FixtureTexture : ComPtr<ID3D11ShaderResourceView>
{
    using ComPtr::operator=;
    // Expose the same texture-owner interface as an engine NiPointer.
    ID3D11ShaderResourceView* get() const
    {
        return Get();
    }
};
struct MaterialFixture
{
    std::array<RE::NiPoint2, 2> texCoordScale{{{0, 0}, {1, 1}}}, texCoordOffset{};
    FixtureTexture diffuseTexture, normalTexture;
    FixtureTexture parentDiffuseTexture, terrainNoiseTexture;
    std::array<FixtureTexture, 5> landscapeDiffuseTexture, landscapeNormalTexture;
    unsigned numLandscapeTextures{5};
};

struct ReplacementLightingMaterialFixture final : RE::BSLightingShaderMaterialBase
{
    std::array<std::uintptr_t, 16> nonTextureFields{};
    Feature feature{};

    // Let one replacement layout report different stock shader features.
    Feature GetFeature() const override
    {
        return feature;
    }

    // The test only reads the existing material.
    RE::BSShaderMaterial* Create() override
    {
        return nullptr;
    }
};

struct IncompatibleShaderMaterialFixture final : RE::BSShaderMaterial
{
    Type type{};

    // Report the shader category without supplying its engine subclass layout.
    Type GetType() const override
    {
        return type;
    }
};

namespace engine_fixture
{
struct ShaderProperty
{
    virtual ~ShaderProperty() = default;
};
struct LightingProperty : ShaderProperty
{};
struct ShaderMaterial
{
    virtual ~ShaderMaterial() = default;
};
struct LightingMaterial : ShaderMaterial
{};
struct LandscapeMaterial : LightingMaterial
{};
} // namespace engine_fixture

// Give the relocated cast the same signature as CommonLib's engine entry point.
void* CastFixtureRTTI(void* object, std::int32_t vfDelta, void* sourceType, void* targetType,
                      std::int32_t isReference)
{
    return __RTDynamicCast(object, vfDelta, sourceType, targetType, isReference);
}

// Map SE address-library IDs to this executable's CRT shim and type descriptors.
void LoadShaderRTTIFixture()
{
    const auto process = GetCurrentProcessId();
    const REL::Version version{1, 5, static_cast<std::uint16_t>(process >> 16),
                               static_cast<std::uint16_t>(process)};
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const std::pair<std::uint64_t, std::uintptr_t> addresses[]{
        {102238, reinterpret_cast<std::uintptr_t>(&CastFixtureRTTI)},
        {686055, reinterpret_cast<std::uintptr_t>(&typeid(engine_fixture::LightingMaterial))},
        {686056, reinterpret_cast<std::uintptr_t>(&typeid(engine_fixture::ShaderMaterial))},
        {691873, reinterpret_cast<std::uintptr_t>(&typeid(engine_fixture::ShaderProperty))},
        {692006, reinterpret_cast<std::uintptr_t>(&typeid(engine_fixture::LightingProperty))},
        {692012, reinterpret_cast<std::uintptr_t>(&typeid(RE::BSLightingShaderMaterialEnvmap))},
        {692014, reinterpret_cast<std::uintptr_t>(&typeid(RE::BSLightingShaderMaterialGlowmap))},
        {692020, reinterpret_cast<std::uintptr_t>(&typeid(engine_fixture::LandscapeMaterial))},
        {692021, reinterpret_cast<std::uintptr_t>(&typeid(RE::BSLightingShaderMaterialLODLandscape))},
        {692023, reinterpret_cast<std::uintptr_t>(&typeid(RE::BSLightingShaderMaterialMultiLayerParallax))},
        {692055, reinterpret_cast<std::uintptr_t>(&typeid(RE::BSEffectShaderMaterial))},
        {692060, reinterpret_cast<std::uintptr_t>(&typeid(RE::BSWaterShaderMaterial))},
    };
    const auto path = std::filesystem::temp_directory_path() /
                      ("windowsill-shader-rtti-" + std::to_string(process) + ".bin");
    {
        std::ofstream file(path, std::ios::binary);
        const std::uint32_t header[]{1, version[0], version[1], version[2], version[3], 0,
                                     sizeof(void*), static_cast<std::uint32_t>(std::size(addresses))};
        file.write(reinterpret_cast<const char*>(header), sizeof(header));
        for (const auto& [id, address] : addresses)
        {
            const auto offset = static_cast<std::uint64_t>(address - base);
            file.put(0); // Store both ID and offset without delta compression.
            file.write(reinterpret_cast<const char*>(&id), sizeof(id));
            file.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
        }
        file.close();
        Require(file.good(), "could not write fixture address library");
    }
    Require(REL::Module::mock(version, REL::Module::Runtime::SE, L"WindowsillComponentTests.exe", base),
            "could not set up fixture runtime");
    const auto loaded = REL::IDDB::inject(path.c_str(), REL::IDDB::Format::SSEv1, version);
    std::filesystem::remove(path);
    Require(loaded, "could not load fixture address library");
}

// Exercise the checked casts and shared texture reader with replacement engine materials.
void CheckShaderMaterialLayouts()
{
    using Feature = RE::BSShaderMaterial::Feature;
    using Type = RE::BSShaderMaterial::Type;
    LoadShaderRTTIFixture();
    engine_fixture::LightingProperty lightingProperty;
    const auto* property = reinterpret_cast<const RE::BSShaderProperty*>(
        static_cast<const engine_fixture::ShaderProperty*>(&lightingProperty));
    Require(CheckedEngineCast<RE::BSLightingShaderProperty>(property) ==
                reinterpret_cast<const RE::BSLightingShaderProperty*>(&lightingProperty),
            "a native lighting property was rejected by the geometry capture guard");
    engine_fixture::LandscapeMaterial landscape;
    const auto* nativeMaterial = reinterpret_cast<const RE::BSShaderMaterial*>(
        static_cast<const engine_fixture::ShaderMaterial*>(&landscape));
    Require(CheckedEngineCast<RE::BSLightingShaderMaterialBase>(nativeMaterial) ==
                reinterpret_cast<const RE::BSLightingShaderMaterialBase*>(&landscape) &&
                CheckedEngineCast<RE::BSLightingShaderMaterialLandscape>(nativeMaterial) ==
                    reinterpret_cast<const RE::BSLightingShaderMaterialLandscape*>(&landscape),
            "a native terrain material was rejected before texture capture");

    ReplacementLightingMaterialFixture replacement;
    replacement.nonTextureFields.fill(1);
    const RE::BSShaderMaterial* material = &replacement;
    Require(CheckedEngineCast<RE::BSLightingShaderMaterialBase>(material) == &replacement,
            "a compatible lighting subclass lost access to common textures");
    for (const auto feature : {Feature::kMultiTexLand, Feature::kMultiTexLandLODBlend})
    {
        replacement.feature = feature;
        Require(!CheckedEngineCast<RE::BSLightingShaderMaterialLandscape>(material),
                "a replacement material with a native landscape feature passed the capture guard");
    }
    for (const auto feature : {Feature::kGlowMap, Feature::kEnvironmentMap,
                               Feature::kMultilayerParallax, Feature::kLODLandNoise})
    {
        replacement.feature = feature;
        const auto textures = ReadLightingMaterialTextures(replacement, material->GetFeature(), true);
        Require(!textures.glow && !textures.environmentMask && !textures.environment && !textures.terrainNoise,
                "the optional texture reader accepted a mismatched lighting layout");
    }
    IncompatibleShaderMaterialFixture incompatible;
    material = &incompatible;
    incompatible.type = Type::kLighting;
    Require(material->GetType() == Type::kLighting &&
                !CheckedEngineCast<RE::BSLightingShaderMaterialBase>(material),
            "a matching category allowed an incompatible lighting layout");
    incompatible.type = Type::kEffect;
    Require(material->GetType() == Type::kEffect && !CheckedEngineCast<RE::BSEffectShaderMaterial>(material),
            "a matching category allowed an incompatible effect layout");
    incompatible.type = Type::kWater;
    Require(material->GetType() == Type::kWater && !CheckedEngineCast<RE::BSWaterShaderMaterial>(material),
            "a matching category allowed an incompatible water layout");
    REL::IDDB::reset();
    REL::Module::reset();
}

struct PreferenceFixture
{
    std::vector<RE::Setting*> settings;

    // Expose the engine's collection lookup while keeping general and preference settings separate.
    RE::Setting* GetSetting(std::string_view name)
    {
        for (auto* setting : settings)
        {
            if (name == setting->GetName())
            {
                return setting;
            }
        }
        return nullptr;
    }
};
// Create the packed vertex and index resources consumed by the renderer.
ComPtr<ID3D11Buffer> MakeTerrainBuffer(ID3D11Device& device, unsigned bytes, unsigned binding)
{
    D3D11_BUFFER_DESC descriptor{};
    descriptor.ByteWidth = bytes;
    descriptor.BindFlags = binding;
    ComPtr<ID3D11Buffer> buffer;
    Require(SUCCEEDED(device.CreateBuffer(&descriptor, nullptr, &buffer)),
            "terrain buffer allocation failed");
    return buffer;
}
// Supply an asymmetric texture with an optional hardware sRGB view.
ComPtr<ID3D11ShaderResourceView> MakeTerrainTexture(ID3D11Device& device,
                                                    const std::array<unsigned, 4>& pixels, bool srgb = false)
{
    D3D11_TEXTURE2D_DESC descriptor{};
    descriptor.Width = descriptor.Height = 2;
    descriptor.MipLevels = descriptor.ArraySize = descriptor.SampleDesc.Count = 1;
    descriptor.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(), 8, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    Require(SUCCEEDED(device.CreateTexture2D(&descriptor, &data, &texture)) &&
                SUCCEEDED(device.CreateShaderResourceView(texture.Get(), nullptr, &view)),
            "terrain texture allocation failed");
    return view;
}
// Read the actual scenery target, including the runtime input layout and pixel shader.
Float4 TerrainPixel(RenderDevice& gpu, unsigned x = 32, unsigned y = 32)
{
    D3D11_TEXTURE2D_DESC descriptor{};
    gpu.sceneTexture->GetDesc(&descriptor);
    descriptor.Width = descriptor.Height = 1;
    descriptor.Usage = D3D11_USAGE_STAGING;
    descriptor.BindFlags = 0;
    descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    Require(SUCCEEDED(gpu.device->CreateTexture2D(&descriptor, nullptr, &staging)),
            "terrain readback failed");
    const D3D11_BOX box{x, y, 0, x + 1, y + 1, 1};
    gpu.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, gpu.sceneTexture.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Require(SUCCEEDED(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "terrain map failed");
    std::array<std::uint16_t, 4> value{};
    std::memcpy(value.data(), mapped.pData, sizeof(value));
    gpu.context->Unmap(staging.Get(), 0);
    return {DirectX::PackedVector::XMConvertHalfToFloat(value[0]),
            DirectX::PackedVector::XMConvertHalfToFloat(value[1]),
            DirectX::PackedVector::XMConvertHalfToFloat(value[2]),
            DirectX::PackedVector::XMConvertHalfToFloat(value[3])};
}
} // namespace

// Select the window with the most surviving pixels instead of the first window in a scene walk.
void CheckSceneryReplayWindow(ws::RenderDevice& gpu)
{
    using namespace ws;
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "replay selection target unavailable");
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.context->VSSetShader(gpu.skyVS.Get(), nullptr, 0);
    gpu.context->PSSetShader(gpu.copyDepthPS.Get(), nullptr, 0);
    auto* depth = gpu.depthSRV.Get();
    gpu.context->PSSetShaderResources(6, 1, &depth);
    SceneryReplayWindow selection;
    const ReplayWindowKey hidden{{1, 0, 0}, Mat4::Identity()};
    const ReplayWindowKey neighborPane{{2, 0, 0}, Mat4::Identity()};
    const ReplayWindowKey correct{{3, 0, 0}, Mat4::Identity()};
    const auto measure = [&](ReplayWindowKey key, LONG right)
    {
        selection.Measure(gpu, key,
                          [&]
                          {
                              const D3D11_RECT scissor{0, 0, right, 64};
                              gpu.context->RSSetScissorRects(1, &scissor);
                              gpu.context->Draw(3, 0);
                          });
    };
    measure(hidden, 0);
    measure(neighborPane, 16);
    measure(correct, 64);
    gpu.context->Flush();
    // A readback fences all three measurements without adding a production polling wait.
    TerrainPixel(gpu);
    selection.Poll(*gpu.context.Get());
    Require(selection.Ready() && selection.Matches(correct) && !selection.Matches(hidden) &&
                !selection.Matches(neighborPane),
            "capture selected an occluded or smaller neighboring window");
    auto changed = correct;
    changed.portal.m[0][3] = 100;
    Require(!selection.Matches(changed), "capture reused a different window portal");
    const auto path = std::filesystem::temp_directory_path() /
                      ("windowsill-view-" + std::to_string(GetCurrentProcessId()) + ".dds");
    Require(SUCCEEDED(SaveSceneryView(*gpu.context.Get(), *gpu.sceneRTV.Get(), path)),
            "actual-view DDS capture failed");
    Require(std::filesystem::file_size(path) > 64 * 64 * 8, "actual-view capture omitted HDR pixels");
    std::filesystem::remove(path);
    selection.Reset();
    Require(!selection.Ready() && selection.NeedsMeasurement(), "diagnostic rearm retained a stale window");
}

// Repeat terrain detail across the entire tile while keeping its diffuse atlas clamped.
void CheckTerrainNoiseWrapping(ws::RenderDevice& gpu, const ws::Config& settings)
{
    using namespace ws;
    gpu.context->ClearState();
    Require(gpu.Resize(96, 96, 1), "noise replay target unavailable");
    struct Vertex
    {
        float position[4];
        std::uint16_t uv[2];
    };
    const Vertex vertices[]{{{-1, -1, .5f, 1}, {0, 0x3c00}},
                            {{-1, 1, .5f, 1}, {0, 0}},
                            {{1, 1, .5f, 1}, {0x3c00, 0}},
                            {{1, -1, .5f, 1}, {0x3c00, 0x3c00}}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    Draw draw;
    draw.vertices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    const std::uint64_t descriptorBits = 0x300000000405ull;
    RE::BSGraphics::VertexDesc descriptor;
    std::memcpy(&descriptor, &descriptorBits, sizeof(descriptor));
    Require(CaptureVertexLayout(4, 6, descriptor, draw), "native terrain noise vertex layout failed");
    draw.diffuse = MakeTerrainTexture(*gpu.device.Get(), {0xffb0b0b0, 0xffb0b0b0, 0xffb0b0b0, 0xffb0b0b0});
    draw.terrainNoise =
        MakeTerrainTexture(*gpu.device.Get(), {0xff000000, 0xffffffff, 0xff444444, 0xffbbbbbb});
    draw.ranges = {{0, 6}};
    draw.clampMode = 0;
    draw.landscape = draw.distant = true;
    draw.detail = {0, 0, 1, 1};
    draw.world = Mat4::Identity();
    RenderParams params;
    params.exteriorDepth = {.5f, 0, 1, 0};
    params.quality.z = 1;
    params.ambient = {1, 1, 1, 0};
    params.camera = {0, 0, 10, 0};
    DrawBindings bindings(gpu, settings);
    const D3D11_VIEWPORT viewport{0, 0, 96, 96, 0, 1};
    const D3D11_RECT scissor{0, 0, 96, 96};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    Require(bindings.PrepareDraw(draw, draw.world, params, 0), "terrain noise binding failed");
    bindings.DrawRanges(draw);
    gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    const auto baseline = TerrainPixel(gpu, 8, 8);
    for (unsigned y : {8u, 40u, 72u})
    {
        for (unsigned x : {8u, 40u, 72u})
        {
            Require(std::abs(TerrainPixel(gpu, x, y).x - baseline.x) < .002f,
                    "clamped terrain noise flattened a repeated part of the tile");
        }
    }
    Require(std::abs(TerrainPixel(gpu, 24, 8).x - baseline.x) > .01f,
            "uniform noise fixture cannot detect loss of texture variation");
    ComPtr<ID3D11SamplerState> diffuseSampler, noiseSampler;
    gpu.context->PSGetSamplers(0, 1, &diffuseSampler);
    gpu.context->PSGetSamplers(5, 1, &noiseSampler);
    D3D11_SAMPLER_DESC diffuseState{}, noiseState{};
    diffuseSampler->GetDesc(&diffuseState);
    noiseSampler->GetDesc(&noiseState);
    Require(diffuseState.AddressU == D3D11_TEXTURE_ADDRESS_CLAMP &&
                noiseState.AddressU == D3D11_TEXTURE_ADDRESS_WRAP &&
                noiseState.AddressV == D3D11_TEXTURE_ADDRESS_WRAP,
            "terrain detail lost its independent native wrap sampler");
}

// Render snow-covered slopes from captured preferences, property controls and a rotated window portal.
void CheckProjectedSurfaceRendering(ws::RenderDevice& gpu, const ws::Config& settings)
{
    using namespace ws;
    gpu.context->ClearState();
    Require(gpu.Resize(96, 96, 1), "projected material target unavailable");
    struct Vertex
    {
        float position[4];
        std::uint16_t uv[2];
        unsigned normal;
        unsigned color;
    };
    Vertex vertices[]{{{-1, -1, .5f, 1}, {0, 0x3c00}, 0xffff8080, 0xffffffff},
                      {{-1, 1, .5f, 1}, {0, 0}, 0xffff8080, 0xffffffff},
                      {{1, 1, .5f, 1}, {0x3c00, 0}, 0xffff8080, 0xffffffff},
                      {{1, -1, .5f, 1}, {0x3c00, 0x3c00}, 0xffff8080, 0xffffffff}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    Draw draw;
    draw.world = Mat4::Identity();
    draw.ranges = {{0, 6}};
    draw.vertices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    const std::uint64_t descriptorBits = 0x0002B00006050407ull;
    RE::BSGraphics::VertexDesc descriptor;
    std::memcpy(&descriptor, &descriptorBits, sizeof(descriptor));
    Require(CaptureVertexLayout(4, 6, descriptor, draw), "projected material source layout failed");
    draw.diffuse = MakeTerrainTexture(*gpu.device.Get(), {0xff303030, 0xff404040, 0xff202020, 0xff505050});
    auto coating = std::make_shared<ProjectedSurface>();
    coating->parameters = ProjectedCoverage({.4f, .25f, 1, 0});
    coating->color = {1, 1, 1, 1};
    coating->textures[0] =
        MakeTerrainTexture(*gpu.device.Get(), {0xff000000, 0xff000000, 0xff000000, 0xff000000});
    coating->textures[1] =
        MakeTerrainTexture(*gpu.device.Get(), {0xffdddddd, 0xff777777, 0xff999999, 0xffeeeeee});
    RE::Setting enabled{"bEnableProjecteUVDiffuseNormals:Display", true};
    RE::Setting diffuseScale{"fProjectedUVDiffuseNormalTilingScale:Display", 1.f};
    RE::Setting detailScale{"fProjectedUVNormalDetailTilingScale:Display", 2.f};
    PreferenceFixture preferences{{&enabled, &diffuseScale, &detailScale}};
    coating->tiling = CaptureProjectedTiling(&preferences, coating->textures[1] != nullptr, false);
    RenderParams params;
    params.exteriorDepth = {.5f, 0, 1, 0};
    params.quality.z = 1;
    params.ambient = {1, 1, 1, 0};
    params.camera = {0, 0, 10, 0};
    DrawBindings bindings(gpu, settings);
    const D3D11_VIEWPORT viewport{0, 0, 96, 96, 0, 1};
    const D3D11_RECT scissor{0, 0, 96, 96};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    // Sample the same retained surface through either the identity or a rotated portal.
    const auto render = [&](const Mat4& portal)
    {
        Require(Inverse(portal, params.skyBasis), "projected material portal is singular");
        params.view = params.skyBasis;
        const auto eye = Transform(portal, {0, 0, 10});
        params.camera = {eye.x, eye.y, eye.z, 0};
        const auto light = TransformDirection(portal, {0.7071068f, 0, 0.7071068f});
        params.lightDirection = {light.x, light.y, light.z, 0};
        auto* target = gpu.sceneRTV.Get();
        gpu.context->OMSetRenderTargets(1, &target, nullptr);
        Require(bindings.PrepareDraw(draw, portal * draw.world, params, 0),
                "projected material binding failed");
        bindings.DrawRanges(draw);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return TerrainPixel(gpu, 24, 24).x;
    };
    const auto identity = Mat4::Identity();
    const float bare = render(identity);
    draw.projectedSurface = coating;
    const float snowy = render(identity);
    Require(snowy > bare + .1f, "projected material flag still renders bare rock/roof texture");
    Require(std::abs(TerrainPixel(gpu, 36, 24).x - snowy) > .02f,
            "projected snow texture became a flat color");

    // The failed runtime lookup used the empty general INI collection, disabling textured snow.
    PreferenceFixture generalSettings;
    coating->tiling = CaptureProjectedTiling(&generalSettings, true, false);
    const float flatSnow = render(identity);
    Require(std::abs(TerrainPixel(gpu, 36, 24).x - flatSnow) < .001f && flatSnow > snowy,
            "the solid-color mountain coating was not reproduced");
    diffuseScale.data.f = .2f;
    detailScale.data.f = .8f;
    coating->tiling = CaptureProjectedTiling(&preferences, true, false);
    Require(coating->tiling.x == .2f && coating->tiling.y == .8f && coating->tiling.z == 1,
            "projected snow ignored its separate preference collection or authored tiling");
    coating->parameters = ProjectedCoverage({.4f, .25f, 5, 0});
    Require(std::abs(render(identity) - snowy) < .003f &&
                std::abs(TerrainPixel(gpu, 36, 24).x - snowy) > .02f,
            "captured snow preferences still replace mountain texture detail with a flat coating");
    enabled.data.b = false;
    Require(CaptureProjectedTiling(&preferences, true, false).z == 0,
            "the user's disabled projected textures were ignored");
    enabled.data.b = true;
    Require(CaptureProjectedTiling(&preferences, false, false).z == 0,
            "a missing snow diffuse texture enabled textured coating");
    Require(CaptureProjectedTiling(static_cast<PreferenceFixture*>(nullptr), true, false).z == 0,
            "unavailable preferences enabled an unknown texture mode");
    diffuseScale.data.f = 1;
    detailScale.data.f = 2;
    coating->tiling = CaptureProjectedTiling(&preferences, true, false);
    coating->parameters = ProjectedCoverage({.4f, .25f, 1, 0});
    Mat4 portal = Mat4::Identity();
    portal.m[0][0] = portal.m[1][1] = 0;
    portal.m[0][1] = -1;
    portal.m[1][0] = 1;
    portal.m[0][3] = 200;
    portal.m[1][3] = -400;
    Require(std::abs(render(portal) - snowy) < .003f, "snow texture moved with the interior window portal");
    for (auto& vertex : vertices)
    {
        vertex.normal = 0xff8080ff;
    }
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    Require(std::abs(render(identity) - bare) < .003f,
            "snow covered a steep rock face below its authored threshold");
    for (auto& vertex : vertices)
    {
        vertex.normal = 0xffff8080;
    }
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    const auto blackNoise = coating->textures[0];
    coating->textures[0] =
        MakeTerrainTexture(*gpu.device.Get(), {0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff});
    coating->parameters = ProjectedCoverage({2, .25f, 1, 0});
    Require(std::abs(render(identity) - bare) < .003f, "projected coverage ignored the retained noise map");
    coating->textures[0] = blackNoise;
    coating->parameters = ProjectedCoverage({.4f, .25f, 1, 0});
    for (auto& vertex : vertices)
    {
        vertex.color = 0x00ffffff;
    }
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    Require(std::abs(render(identity) - bare) < .003f, "snow ignored the authored vertex coverage mask");
    coating->flags.x = 1;
    Require(std::abs(render(identity) - snowy) < .003f,
            "tree/LOD materials incorrectly used vertex opacity for snow coverage");
    coating->flags.y = 1;
    Require(std::abs(render(identity) - bare) < .003f,
            "HD object LOD omitted its authored snow alpha adjustment");
    for (auto& vertex : vertices)
    {
        vertex.color = 0xffffffff;
    }
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    coating->flags = {};
    params.sunlight = {.5f, .5f, .5f, 0};
    const float unperturbed = render(identity);
    coating->textures[2] =
        MakeTerrainTexture(*gpu.device.Get(), {0xffff80d0, 0xffff80d0, 0xffff80d0, 0xffff80d0});
    coating->textures[3] =
        MakeTerrainTexture(*gpu.device.Get(), {0xffff8080, 0xffff8080, 0xffff8080, 0xffff8080});
    coating->flags.z = coating->flags.w = 1;
    const float perturbed = render(identity);
    Require(std::abs(perturbed - unperturbed) > .02f,
            "projected surface normal maps did not affect lighting");
    Require(std::abs(render(portal) - perturbed) < .003f,
            "projected normal lighting changed across a rotated portal");
    coating->flags = {};
    params.sunlight = {};
    coating->tiling.z = 0;
    coating->parameters = ProjectedCoverage({.4f, .25f, 1, 1});
    Require(coating->parameters.x == 0 && coating->parameters.w == 1 &&
                std::abs(render(identity) - bare) < .003f,
            "property alpha failed to suppress projected coverage");
    coating->parameters = ProjectedCoverage({.4f, .25f, 1, 0});
    coating->tiling.z = 0;
    Require(render(identity) > snowy, "native color-only projected material fallback was dropped");
    draw.projectedSurface.reset();
    Require(std::abs(render(identity) - bare) < .003f, "projected state leaked into an ordinary material");
}

// Reproduce exact buffer bytes, exposed texture mips, constants, and ranges without touching live inputs.
void CheckSceneryReplay(ws::RenderDevice& gpu)
{
    using namespace ws;
    Draw draw;
    draw.distant = true;
    draw.vertices = MakeTerrainBuffer(*gpu.device.Get(), 32, D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeTerrainBuffer(*gpu.device.Get(), 12, D3D11_BIND_INDEX_BUFFER);
    const std::array<unsigned, 8> original{1, 2, 3, 4, 5, 6, 7, 8};
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, original.data(), 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, original.data(), 0, 0);
    draw.diffuse = MakeTerrainTexture(*gpu.device.Get(), {0xff112233, 0xff445566, 0xff778899, 0xffaabbcc});
    draw.ranges = {{3, 3}};
    unsigned probeBytes = 0;
    CaptureSceneryProbe(*gpu.context.Get(), draw, probeBytes);
    Require(probeBytes == 44 && draw.probeVertices && draw.probeIndices,
            "before-transition scenery probe was not captured");
    const std::array<unsigned, 8> changed{8, 7, 6, 5, 4, 3, 2, 1};
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, changed.data(), 0, 0);
    RenderParams params;
    params.uvTransform = {2, 3, 4, 5};

    // Include a block-compressed final mip smaller than its four-pixel block.
    D3D11_TEXTURE2D_DESC descriptor{};
    descriptor.Width = descriptor.Height = 4;
    descriptor.MipLevels = 3;
    descriptor.ArraySize = descriptor.SampleDesc.Count = 1;
    descriptor.Format = DXGI_FORMAT_BC1_UNORM;
    descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const std::uint64_t block = 0x1234567812345678;
    const D3D11_SUBRESOURCE_DATA levels[]{{&block, 8, 8}, {&block, 8, 8}, {&block, 8, 8}};
    ComPtr<ID3D11Texture2D> texture;
    Require(SUCCEEDED(gpu.device->CreateTexture2D(&descriptor, levels, &texture)),
            "replay BC texture failed");
    Require(SUCCEEDED(gpu.device->CreateShaderResourceView(texture.Get(), nullptr, &draw.normal)),
            "replay BC view failed");
    auto landscape = std::make_shared<LandscapeSurface>();
    landscape->diffuse[0] = draw.diffuse;
    landscape->normal[5] = draw.normal;
    landscape->flags = {1, 1, 0, 32};
    draw.landscapeLayers = landscape;
    auto coating = std::make_shared<ProjectedSurface>();
    coating->textures = {draw.diffuse, draw.diffuse, draw.normal, draw.normal};
    coating->parameters = ProjectedCoverage({.4f, .25f, 1, 0});
    draw.projectedSurface = coating;
    params.projectedParameters = coating->parameters;
    draw.landOffset = 16;
    SceneryReplay replay;
    replay.Window(1, 64, 32, {0, 0, 64, 32});
    replay.Capture(gpu, draw, params, 1);
    replay.Capture(gpu, draw, params, 2);
    const auto archive = replay.Finish();
    Require(archive.starts_with("WSREPLAY"), "replay signature missing");
    unsigned bufferCount = 0, textureCount = 0, drawCount = 0, landscapeCount = 0, coatingCount = 0;
    const auto read = [&](std::size_t offset)
    {
        unsigned value{};
        Require(offset + sizeof(value) <= archive.size(), "truncated replay integer");
        std::memcpy(&value, archive.data() + offset, sizeof(value));
        return value;
    };
    for (std::size_t offset = 12; offset < archive.size();)
    {
        const auto size = read(offset + 4);
        Require(offset + 8 + size <= archive.size(), "truncated replay record");
        const auto tag = std::string_view(archive).substr(offset, 4);
        const auto payload = offset + 8;
        if (tag == "BUFF")
        {
            ++bufferCount;
            const auto* expected = read(payload) == 1 ? changed.data() : original.data();
            Require(std::memcmp(archive.data() + payload + 4, expected, size - 4) == 0,
                    "replay changed vertex/index bytes");
        }
        if (tag == "TEX2")
        {
            ++textureCount;
            D3D11_TEXTURE2D_DESC saved{};
            std::memcpy(&saved, archive.data() + payload + 4, sizeof(saved));
            auto mipOffset = payload + 4 + sizeof(saved) + sizeof(DXGI_FORMAT);
            for (unsigned mip = 0; mip < saved.MipLevels; ++mip)
            {
                const auto pitch = read(mipOffset), rows = read(mipOffset + 4);
                Require(rows == (saved.Format == DXGI_FORMAT_BC1_UNORM ? 1u : 2u), "wrong replay block rows");
                if (saved.Format == DXGI_FORMAT_BC1_UNORM)
                {
                    Require(std::memcmp(archive.data() + mipOffset + 8, &block, 8) == 0,
                            "replay lost a compressed texture mip");
                }
                else
                {
                    Require(read(mipOffset + 8) == 0xff112233, "replay lost texture pixels");
                }
                mipOffset += 8 + pitch * rows;
            }
            Require(mipOffset == payload + size, "replay texture payload length is inconsistent");
        }
        if (tag == "LAND")
        {
            ++landscapeCount;
            Require(size == 68 && read(payload + 4) == 1 && read(payload + 48) == 2 &&
                        read(payload + 28) == 0,
                    "layered terrain replay renumbered slots or lost a normal map");
        }
        if (tag == "PROJ")
        {
            ++coatingCount;
            Require(size == 20 && read(payload + 4) == 1 && read(payload + 8) == 1 &&
                        read(payload + 12) == 2 && read(payload + 16) == 2,
                    "projected material replay lost or reordered its snow textures");
        }
        if (tag == "DRAW")
        {
            ++drawCount;
            const auto constants =
                payload + 6 * sizeof(unsigned) + sizeof(std::uint64_t) + 15 * sizeof(unsigned);
            Require(std::memcmp(archive.data() + constants, &params, sizeof(params)) == 0,
                    "replay changed uploaded draw constants");
            Require(read(constants + sizeof(params)) == 1 && read(constants + sizeof(params) + 4) == 3,
                    "replay omitted visible index ranges");
        }
        offset += 8 + size;
    }
    Require(bufferCount == 4 && textureCount == 2 && drawCount == 2 && landscapeCount == 2 &&
                coatingCount == 2,
            "replay duplicated resources or lost a window draw");
    SceneryReplay bounded(32);
    bounded.Capture(gpu, draw, params, 1);
    Require(bounded.Finish().size() <= 32, "replay exceeded its hard byte limit");
}

// Ensure automatic scenery diagnostics preserve material, vertex, and exposed texture identities.
void CheckSceneryDiagnostics(ws::RenderDevice& gpu)
{
    using namespace ws;
    Draw draw;
    draw.distant = true;
    draw.materialFeature = 18;
    draw.diffuseRenderTarget = 7;
    draw.shaderFlags = 0x1234;
    draw.geometryType = 9;
    draw.hasUV = true;
    draw.uvOffset = 16;
    draw.stride = 20;
    draw.vertexCount = 4;
    draw.count = 6;
    draw.vertices = MakeTerrainBuffer(*gpu.device.Get(), 80, D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeTerrainBuffer(*gpu.device.Get(), 12, D3D11_BIND_INDEX_BUFFER);
    draw.diffuse = MakeTerrainTexture(*gpu.device.Get(), {0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff});
    const auto description = SceneryDiagnostic(draw);
    for (const auto* expected :
         {"feature=18", "flags=0000000000001234", "type=9", "rt=7", "stride=20 vertices=4 indices=6",
          "uv=true:16", "vb=80/0 ib=12/0", "diffuse=[2x2 mip=0/1 viewMips=1 fmt=28 dim=4"})
    {
        Require(description.find(expected) != std::string::npos,
                "scenery diagnostics lost an input identity");
    }
    Require(DiagnoseScenery(draw), "distant mountain diagnostics were omitted");
    draw.distant = false;
    Require(!DiagnoseScenery(draw), "ordinary small scenery flooded terrain diagnostics");
    draw.radius = 2048;
    Require(DiagnoseScenery(draw), "large ordinary mountain meshes were omitted from diagnostics");
    draw.water = std::make_shared<WaterSurface>();
    Require(!DiagnoseScenery(draw), "water flooded the mountain diagnostic batch");
}

// Verify six terrain slots, packed weights, UV buffer selection, normals, and resource accounting.
void CheckLandscapeRendering(ws::RenderDevice& gpu, const ws::Config& settings)
{
    using namespace ws;
    CheckShaderMaterialLayouts();
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "terrain targets unavailable");
    MaterialFixture source;
    const std::array<unsigned, 6> colors{0xff0000ff, 0xff00ff00, 0xffff0000,
                                         0xff00ffff, 0xffffff00, 0xff800080};
    std::array<ComPtr<ID3D11ShaderResourceView>, 6> textures;
    for (unsigned index = 0; index < textures.size(); ++index)
    {
        const auto color = colors[index];
        textures[index] = MakeTerrainTexture(*gpu.device.Get(), {color, color, color, color}, index == 5);
    }
    source.diffuseTexture = textures[0];
    std::copy(textures.begin() + 1, textures.end(), source.landscapeDiffuseTexture.begin());
    source.landscapeNormalTexture[4] =
        MakeTerrainTexture(*gpu.device.Get(), {0xff8080ff, 0xff8080ff, 0xff8080ff, 0xff8080ff});
    const auto retain = [](ID3D11ShaderResourceView* view) { return ComPtr<ID3D11ShaderResourceView>{view}; };
    auto layers = std::make_shared<LandscapeSurface>(CaptureLandscapeLayers(source, retain));
    Require(layers->flags.y == 63 && layers->flags.z == 32 && layers->flags.w == 32,
            "terrain capture lost a diffuse/normal slot or its color space");
    Draw draw;
    draw.vertices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(TerrainVertex) * 4, D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeTerrainBuffer(*gpu.device.Get(), 12, D3D11_BIND_INDEX_BUFFER);
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    // Position, half UV, and two RGBA8 weight groups encoded in an engine vertex descriptor.
    const std::uint64_t descriptorBits = 0x8300400000306ull;
    RE::BSGraphics::VertexDesc descriptor;
    std::memcpy(&descriptor, &descriptorBits, sizeof(descriptor));
    Require(CaptureVertexLayout(4, 6, descriptor, draw) && draw.landOffset == 16 && draw.uvOffset == 12 &&
                draw.stride == sizeof(TerrainVertex),
            "capture rejected the packed-byte terrain layout or decoded its offsets incorrectly");
    auto truncated = draw;
    const std::uint64_t truncatedBits = 0x8300500000306ull;
    std::memcpy(&descriptor, &truncatedBits, sizeof(descriptor));
    Require(!CaptureVertexLayout(4, 6, descriptor, truncated),
            "capture accepted terrain weights extending beyond the vertex stride");
    draw.landscape = true;
    draw.ranges = {{0, 6}};
    draw.world = Mat4::Identity();
    draw.diffuse = source.diffuseTexture;
    draw.landscapeLayers = layers;
    draw.detail.w = 1;
    draw.clampMode = 0;
    DrawBindings bindings(gpu, settings);
    RenderParams params{};
    params.view = Mat4::Identity();
    params.camera = {0, 0, 10, 0};
    params.viewport = {1.f / 64, 1.f / 64, 0, 1};
    params.settings.x = params.quality.z = params.exteriorDepth.z = 1;
    params.ambient = {1, 1, 1, 0};
    D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetState(gpu.raster.Get());
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    // Send packed blend weights through the production indexed draw path.
    const auto render = [&](const std::array<float, 6>& weights, unsigned buffer = 1)
    {
        TerrainVertex vertices[]{{-1, -1, .5f, 0, 0x3c00},
                                 {-1, 1, .5f, 0, 0},
                                 {1, 1, .5f, 0x3c00, 0},
                                 {1, -1, .5f, 0x3c00, 0x3c00}};
        for (auto& vertex : vertices)
        {
            for (unsigned index = 0; index < weights.size(); ++index)
            {
                vertex.weights[index] = static_cast<std::uint8_t>(std::lround(255 * weights[index]));
            }
        }
        gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
        draw.uvTransform = MaterialUVTransform(source, buffer);
        const float clear[4]{};
        gpu.context->ClearRenderTargetView(target, clear);
        Require(bindings.PrepareDraw(draw, draw.world, params, 0), "terrain binding failed");
        bindings.DrawRanges(draw);
        return TerrainPixel(gpu);
    };
    for (unsigned index = 0; index < 6; ++index)
    {
        std::array<float, 6> weights{};
        weights[index] = 1;
        const auto pixel = render(weights);
        const float expectedRed[]{1, 0, 0, 1, 0, .216f};
        const float expectedGreen[]{0, 1, 0, 1, 1, 0};
        const float expectedBlue[]{0, 0, 1, 0, 1, .216f};
        Require(std::abs(pixel.x - expectedRed[index]) < .02f &&
                    std::abs(pixel.y - expectedGreen[index]) < .02f &&
                    std::abs(pixel.z - expectedBlue[index]) < .02f && pixel.w > .99f,
                "an authored terrain layer was flattened, renumbered, or decoded twice");
    }
    const auto blended = render({.5f, .5f, 0, 0, 0, 0});
    Require(std::abs(blended.x - .214f) < .02f && std::abs(blended.y - .214f) < .02f && blended.z < .01f,
            "terrain blend weights were ignored or used as vertex colors");
    params.ambient = {};
    params.sunlight = {1, 1, 1, 0};
    params.lightDirection = {1, 0, 0, 0};
    const auto mapped = render({0, 0, 0, 0, 0, 1});
    params.lightDirection.x = -1;
    const auto unlit = render({0, 0, 0, 0, 0, 1});
    Require(std::abs(mapped.x - unlit.x) > .15f, "the sixth terrain normal map was discarded");
    params.sunlight = {};
    params.ambient = {1, 1, 1, 0};
    source.diffuseTexture =
        MakeTerrainTexture(*gpu.device.Get(), {0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff});
    draw.diffuse = source.diffuseTexture;
    draw.landscapeLayers = std::make_shared<LandscapeSurface>(CaptureLandscapeLayers(source, retain));
    render({1, 0, 0, 0, 0, 0}, 0);
    const auto staleFirst = TerrainPixel(gpu, 15, 15), staleSecond = TerrainPixel(gpu, 48, 48);
    Require(std::abs(staleFirst.x - staleSecond.x) < .01f,
            "the stale UV-buffer fixture no longer reproduces a flat tile");
    render({1, 0, 0, 0, 0, 0}, 1);
    const auto activeFirst = TerrainPixel(gpu, 15, 15), activeSecond = TerrainPixel(gpu, 48, 48);
    Require(activeFirst.x > .9f && activeFirst.y < .01f && activeSecond.y > .9f,
            "the active terrain UV transform still produces flat or striped tiles");
    source.texCoordOffset[1] = {4, -3};
    render({1, 0, 0, 0, 0, 0}, 1);
    const auto repeatedFirst = TerrainPixel(gpu, 15, 15), repeatedSecond = TerrainPixel(gpu, 48, 48);
    Require(std::abs(repeatedFirst.x - activeFirst.x) < .01f &&
                std::abs(repeatedFirst.y - activeFirst.y) < .01f &&
                std::abs(repeatedSecond.y - activeSecond.y) < .01f,
            "native landscape layers were clamped outside the first texture repeat");
    source.texCoordOffset[1] = {};
    source.diffuseTexture.Reset();
    source.numLandscapeTextures = 999;
    draw.diffuse = source.landscapeDiffuseTexture[0];
    draw.landscapeLayers = std::make_shared<LandscapeSurface>(CaptureLandscapeLayers(source, retain));
    const auto missingBase = render({0, 1, 0, 0, 0, 0});
    Require(missingBase.y > .99f && missingBase.x < .01f && draw.landscapeLayers->flags.y == 62,
            "a missing terrain base shifted its overlay slots or escaped the layer bound");
    Snapshot snapshot;
    snapshot.geometry = {draw, draw};
    Config budgetSettings = settings;
    budgetSettings.maxRetainedMiB = 1;
    budgetSettings.maxDraws = 2;
    RetainWithinBudget(snapshot, budgetSettings);
    const auto expectedBytes = sizeof(TerrainVertex) * 4 + 12 + 6 * 16 + 2 * sizeof(LandscapeSurface);
    Require(snapshot.geometry.size() == 2 && snapshot.retainedBytes == expectedBytes,
            "terrain textures were omitted from the budget or shared resources were charged twice");
    source.numLandscapeTextures = 0;
    source.parentDiffuseTexture = textures[0];
    source.terrainNoiseTexture = textures[1];
    const auto unavailable = CaptureLandscapeLayers(source, retain);
    Require(unavailable.flags.y == 0,
            "a missing terrain diffuse borrowed an unrelated parent or noise texture");
    draw.landscapeLayers.reset();
    render({1, 0, 0, 0, 0, 0});
    Require(params.landscapeLayers.x == 0, "terrain constants leaked into ordinary scenery");
    std::array<ID3D11ShaderResourceView*, 12> bound{};
    gpu.context->PSGetShaderResources(20, 12, bound.data());
    for (auto* view : bound)
    {
        if (view)
        {
            view->Release();
        }
        Require(!view, "terrain texture bindings leaked into another material");
    }
    gpu.context->ClearState();
}

// Preserve upward-wound terrain under the game's camera handedness, independent of portal rotation.
void CheckTerrainFrontFaces(ws::RenderDevice& gpu, const ws::Config& settings)
{
    using namespace ws;
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "terrain winding target unavailable");
    struct Vertex
    {
        float x, y, z, unused;
        std::uint16_t u, v;
    };
    const Vertex vertices[]{{-500, -500, 0, 0, 0, 0}, {500, -500, 0, 0, 0x3c00, 0},
                            {500, 500, 0, 0, 0x3c00, 0x3c00}, {-500, 500, 0, 0, 0, 0x3c00}};
    // Both triangles have an upward geometric normal, as the retained terrain tiles do.
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    Draw draw;
    draw.vertices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    const std::uint64_t descriptorBits = 0x300000000405ull;
    RE::BSGraphics::VertexDesc descriptor;
    std::memcpy(&descriptor, &descriptorBits, sizeof(descriptor));
    Require(CaptureVertexLayout(4, 6, descriptor, draw), "terrain winding source layout failed");
    draw.ranges = {{0, 6}};
    draw.landscape = true;
    draw.diffuse = MakeTerrainTexture(*gpu.device.Get(), {0xff00ff00, 0xff00ff00, 0xff00ff00, 0xff00ff00});
    draw.world = Mat4::Identity();
    draw.world.m[0][0] = draw.world.m[1][1] = draw.world.m[2][2] = 4;
    draw.world.m[0][3] = 12000;
    draw.world.m[1][3] = -6000;
    draw.world.m[2][3] = 500;
    DrawBindings bindings(gpu, settings);
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    const D3D11_RECT scissor{0, 0, 64, 64};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    // Build the native right/up/forward camera basis, rather than a left-handed test projection.
    const auto render = [&](Vec3 horizontal, const Mat4& portal, bool below, bool twoSided)
    {
        const float q = std::sqrt(.5f);
        const float height = below ? -3000.f : 3000.f;
        const Vec3 center{12000, -6000, 500};
        const Vec3 eye{center.x - horizontal.x * 3000, center.y - horizontal.y * 3000, center.z + height};
        const Vec3 right{horizontal.y, -horizontal.x, 0};
        const Vec3 up{horizontal.x * q * (below ? -1.f : 1.f),
                       horizontal.y * q * (below ? -1.f : 1.f), q};
        const Vec3 forward{horizontal.x * q, horizontal.y * q, below ? q : -q};
        Mat4 outdoorView{};
        const Vec3 axes[]{right, up, forward};
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const unsigned row = axis == 2 ? 3 : axis;
            const float scale = axis == 2 ? 1.f : 1.5f;
            outdoorView.m[row][0] = axes[axis].x * scale;
            outdoorView.m[row][1] = axes[axis].y * scale;
            outdoorView.m[row][2] = axes[axis].z * scale;
            outdoorView.m[row][3] =
                -(axes[axis].x * eye.x + axes[axis].y * eye.y + axes[axis].z * eye.z) * scale;
        }
        outdoorView.m[2][3] = 15;
        RenderParams params;
        Require(Inverse(portal, params.skyBasis), "terrain winding portal is singular");
        params.view = outdoorView * params.skyBasis;
        const auto roomEye = Transform(portal, eye);
        params.camera = {roomEye.x, roomEye.y, roomEye.z, 0};
        params.ambient = {1, 1, 1, 0};
        params.exteriorDepth = {15, 1, 1, 0};
        params.quality.z = 1;
        draw.cullExteriorBackFaces = CullSceneryBackFaces(true, false, false, twoSided, draw.landscape);
        gpu.context->RSSetState(gpu.SceneryRasterizer(draw));
        gpu.context->PSSetShader(draw.distant ? gpu.lodScenePS.Get() : gpu.scenePS.Get(), nullptr, 0);
        auto* target = gpu.sceneRTV.Get();
        const float clear[4]{};
        gpu.context->ClearRenderTargetView(target, clear);
        gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
        Require(bindings.PrepareDraw(draw, portal * draw.world, params, 0), "terrain winding draw failed");
        bindings.DrawRanges(draw);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return TerrainPixel(gpu);
    };
    for (const bool distant : {false, true})
    {
        draw.distant = distant;
        for (const float scale : {.5f, 1.f, 2.f})
        {
            Mat4 portal = Mat4::Identity();
            portal.m[0][0] = portal.m[1][1] = 0;
            portal.m[0][1] = -scale;
            portal.m[1][0] = portal.m[2][2] = scale;
            portal.m[0][3] = 30000;
            portal.m[1][3] = -20000;
            for (const Vec3 direction : {Vec3{0, 1, 0}, Vec3{1, 0, 0}, Vec3{0, -1, 0}, Vec3{-1, 0, 0}})
            {
                Require(render(direction, portal, false, false).y > .99f,
                        "the native camera culled the mountain's upward-facing terrain triangles");
                Require(render(direction, portal, true, false).w == 0,
                        "the native camera kept the terrain underside instead of its top surface");
                Require(render(direction, portal, true, true).y > .99f,
                        "explicitly two-sided terrain lost its back face");
            }
        }
    }
    gpu.context->ClearState();
}

// Reproduce a coarse mountain covering detailed terrain, then replay native loaded-region displacement.
void CheckTerrainLODOcclusion(ws::RenderDevice& gpu, const ws::Config& settings)
{
    using namespace ws;
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "terrain LOD targets unavailable");
    struct LODVertex
    {
        float x, y, z, unused;
        std::uint16_t u, v;
    };
    static_assert(sizeof(LODVertex) == 20);
    const LODVertex vertices[]{{-500, -500, 0, 0, 0, 0x3c00},
                               {-500, 500, 0, 0, 0, 0},
                               {500, 500, 0, 0, 0x3c00, 0},
                               {500, -500, 0, 0, 0x3c00, 0x3c00}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    Draw coarse;
    coarse.vertices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    coarse.indices = MakeTerrainBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(coarse.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(coarse.indices.Get(), 0, nullptr, indices, 0, 0);
    const std::uint64_t descriptorBits = (3ull << 44) | (4ull << 8) | 5ull;
    RE::BSGraphics::VertexDesc descriptor;
    std::memcpy(&descriptor, &descriptorBits, sizeof(descriptor));
    Require(CaptureVertexLayout(4, 6, descriptor, coarse), "terrain LOD vertex capture failed");
    coarse.ranges = {{0, 6}};
    coarse.landscape = coarse.distant = true;
    coarse.diffuse = MakeTerrainTexture(*gpu.device.Get(), {0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff});
    const auto detailedTexture =
        MakeTerrainTexture(*gpu.device.Get(), {0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff});
    const Float4 loadedRegion{12000, -6000, 8192, 8192};
    coarse.terrainLODRange = CaptureTerrainLODRange(loadedRegion);
    Require(coarse.terrainLODRange.x == loadedRegion.x && coarse.terrainLODRange.z == 8177,
            "capture lost the absolute exterior grid or the native terrain border");
    for (const auto invalid :
         {Float4{}, Float4{0, 0, 15, 4096}, Float4{0, 0, std::numeric_limits<float>::quiet_NaN(), 4096}})
    {
        Require(CaptureTerrainLODRange(invalid).z == 0, "an unavailable terrain region enabled displacement");
    }
    DrawBindings bindings(gpu, settings);
    RenderParams params;
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    const D3D11_RECT scissor{0, 0, 64, 64};
    // Render high-detail terrain first and the coarse tile through the real deferred LOD depth pass.
    const auto render = [&](const Draw& mountain, const Mat4& portal, bool includeLOD, bool oldPosition,
                            const TerrainCoverage& coverage = {})
    {
        ID3D11ShaderResourceView* empty = nullptr;
        gpu.context->PSSetShaderResources(6, 1, &empty);
        gpu.context->RSSetViewports(1, &viewport);
        gpu.context->RSSetScissorRects(1, &scissor);
        gpu.context->RSSetState(gpu.windowRaster.Get());
        gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
        auto* constants = gpu.constants.Get();
        gpu.context->VSSetConstantBuffers(0, 1, &constants);
        gpu.context->PSSetConstantBuffers(0, 1, &constants);
        auto detailed = mountain;
        detailed.diffuse = detailedTexture;
        detailed.distant = false;
        detailed.terrainLODRange = {};
        detailed.world.m[2][3] = 300;
        const Vec3 outdoorCenter{mountain.world.m[0][3], mountain.world.m[1][3], 0};
        const Vec3 roomCenter = Transform(portal, outdoorCenter);
        const float roomScale = std::sqrt(Distance2(TransformDirection(portal, {0, 0, 1}), {}));
        params = RenderParams{};
        params.terrainCoverage = coverage;
        params.view = {};
        params.view.m[0][0] = params.view.m[1][1] = 1;
        params.view.m[0][3] = -roomCenter.x;
        params.view.m[1][3] = -roomCenter.y;
        params.view.m[3][2] = -1;
        params.view.m[3][3] = roomCenter.z + 2000 * roomScale;
        params.camera = {roomCenter.x, roomCenter.y, params.view.m[3][3], 0};
        params.exteriorDepth = {15, 1, 1, 0};
        params.viewport = {1.f / 64, 1.f / 64, 0, 1};
        params.quality.z = 1 / roomScale;
        params.ambient = {1, 1, 1, 0};
        params.settings.x = 1;
        auto* target = gpu.sceneRTV.Get();
        const float clear[4]{};
        gpu.context->ClearRenderTargetView(target, clear);
        gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
        gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
        gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
        Require(bindings.PrepareDraw(detailed, portal * detailed.world, params, 0), "detail draw failed");
        bindings.DrawRanges(detailed);
        if (includeLOD)
        {
            auto* detailedDepth = gpu.CopySceneryDepth();
            Require(detailedDepth != nullptr, "terrain LOD depth copy failed");
            gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
            gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
            gpu.context->PSSetShader(gpu.lodScenePS.Get(), nullptr, 0);
            gpu.context->PSSetShaderResources(6, 1, &detailedDepth);
            auto retained = mountain;
            if (oldPosition)
            {
                retained.terrainLODRange = {};
            }
            Require(bindings.PrepareDraw(retained, portal * retained.world, params, 0), "coarse draw failed");
            bindings.DrawRanges(retained);
        }
        gpu.context->PSSetShaderResources(6, 1, &empty);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return TerrainPixel(gpu);
    };
    // Compare submitted color, rather than duplicating the vertex displacement in a CPU expectation.
    const auto difference = [](Float4 first, Float4 second)
    { return std::abs(first.x - second.x) + std::abs(first.y - second.y) + std::abs(first.z - second.z); };
    for (const float tileScale : {4.f, 8.f, 16.f})
    {
        coarse.world = Mat4::Identity();
        coarse.world.m[0][0] = coarse.world.m[1][1] = coarse.world.m[2][2] = tileScale;
        coarse.world.m[0][3] = loadedRegion.x;
        coarse.world.m[1][3] = loadedRegion.y;
        coarse.world.m[2][3] = 500;
        for (const float windowScale : {.5f, 1.f, 2.f})
        {
            auto portal = Mat4::Identity();
            portal.m[0][0] = portal.m[1][1] = 0;
            portal.m[0][1] = -windowScale;
            portal.m[1][0] = portal.m[2][2] = windowScale;
            portal.m[0][3] = 100000;
            portal.m[1][3] = -200000;
            portal.m[2][3] = 3000;
            const auto reference = render(coarse, portal, false, false);
            const auto previous = render(coarse, portal, true, true);
            Require(reference.w > .99f && difference(reference, previous) > .5f,
                    "the coarse mountain covering the detailed surface was not reproduced");
            const auto corrected = render(coarse, portal, true, false);
            Require(difference(reference, corrected) < .01f,
                    "coarse terrain still hides detailed mountain textures inside the captured grid");
            auto outside = coarse;
            outside.terrainLODRange.x += 100000;
            Require(difference(previous, render(outside, portal, true, false)) < .01f,
                    "terrain outside the loaded grid lost its original skyline");
            auto objectLOD = coarse;
            objectLOD.landscape = false;
            Require(difference(previous, render(objectLOD, portal, true, false)) < .01f,
                    "the terrain displacement altered an object LOD draw");
        }
        Vec3 center{loadedRegion.x, loadedRegion.y, 500};
        float radius = std::sqrt(2.f) * 500 * tileScale;
        ExpandTerrainLODBounds(coarse.world, coarse.terrainLODRange, center, radius);
        for (const auto& vertex : vertices)
        {
            const Vec3 original = Transform(coarse.world, {vertex.x, vertex.y, vertex.z});
            const Vec3 lowered = Transform(coarse.world, {vertex.x, vertex.y, vertex.z - 230.000001f});
            Require(Distance2(center, original) <= radius * radius + 16 &&
                        Distance2(center, lowered) <= radius * radius + 16,
                    "retained bounds clipped the lowered tile or its unchanged skyline");
        }
    }
    // A tile crossing the grid boundary must lower only its covered vertices.
    coarse.world = Mat4::Identity();
    coarse.world.m[0][0] = coarse.world.m[1][1] = coarse.world.m[2][2] = 4;
    coarse.world.m[0][3] = loadedRegion.x;
    coarse.world.m[1][3] = loadedRegion.y;
    coarse.world.m[2][3] = 500;
    render(coarse, Mat4::Identity(), false, false);
    const auto detailedLeft = TerrainPixel(gpu, 8, 32), detailedRight = TerrainPixel(gpu, 62, 32);
    auto gridEdge = coarse;
    gridEdge.terrainLODRange = {loadedRegion.x - 2000, loadedRegion.y, 2000, 8177};
    render(gridEdge, Mat4::Identity(), true, false);
    Require(difference(detailedLeft, TerrainPixel(gpu, 8, 32)) < .01f &&
                difference(detailedRight, TerrainPixel(gpu, 62, 32)) > .5f,
            "a grid-edge tile either hid loaded detail or lowered its uncovered skyline");

    // Let the real budget drop one quadrant and verify the coarse fallback on the uncovered side.
    coarse.world.m[0][3] = 6 * TerrainPatch::width;
    coarse.world.m[1][3] = -3 * TerrainPatch::width;
    auto left = coarse;
    left.distant = false;
    left.terrainPatch = TerrainPatch{5, -4};
    auto layers = std::make_shared<LandscapeSurface>();
    layers->diffuse[0] = left.diffuse;
    D3D11_TEXTURE2D_DESC layerDesc{};
    layerDesc.Width = layerDesc.Height = 512;
    layerDesc.MipLevels = layerDesc.ArraySize = layerDesc.SampleDesc.Count = 1;
    layerDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    layerDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> layerTexture;
    Require(SUCCEEDED(gpu.device->CreateTexture2D(&layerDesc, nullptr, &layerTexture)) &&
                SUCCEEDED(gpu.device->CreateShaderResourceView(layerTexture.Get(), nullptr, &layers->normal[0])),
            "ground detail texture was unavailable");
    left.landscapeLayers = layers;
    auto otherLeft = left;
    otherLeft.terrainPatch = TerrainPatch{5, -3};
    auto missing = left;
    missing.terrainPatch = TerrainPatch{6, -4};
    missing.vertices = MakeTerrainBuffer(*gpu.device.Get(), 2 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    Snapshot limited;
    limited.geometry = {coarse, left, otherLeft, missing};
    auto budget = settings;
    budget.maxRetainedMiB = 1;
    RetainWithinBudget(limited, budget);
    Require(limited.geometry.size() == 3 && limited.terrainCoverage.active &&
                std::ranges::none_of(limited.geometry, [](const Draw& draw) { return draw.landscapeLayers != nullptr; }),
            "the capture lost affordable ground geometry or failed to omit the expensive terrain layers");

    render(coarse, Mat4::Identity(), false, false);
    const auto coveredReference = TerrainPixel(gpu, 8, 32);
    render(coarse, Mat4::Identity(), true, true);
    const auto originalGround = TerrainPixel(gpu, 54, 32);
    render(coarse, Mat4::Identity(), true, false, limited.terrainCoverage);
    Require(difference(coveredReference, TerrainPixel(gpu, 8, 32)) < .01f &&
                difference(originalGround, TerrainPixel(gpu, 54, 32)) < .01f,
            "coarse terrain sank below a quadrant whose detailed ground exceeded the capture budget");
    gpu.context->ClearState();
}
