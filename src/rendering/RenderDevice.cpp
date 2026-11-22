// Create the Direct3D resources, shaders, and states for exterior rendering.
#include "rendering/RenderDevice.h"
#include "rendering/D3DHelpers.h"
#include "WindowsillShaderSource.h"
#include "geometry/SurfacePolicy.h"
#include "windows/TextureAperture.h"
#include "rendering/ShadowPolicy.h"
#include "rendering/ProjectionPolicy.h"

namespace ws
{
namespace
{
// Compile one entry point from the embedded renderer HLSL.
ComPtr<ID3DBlob> Compile(const char* entry, const char* profile)
{
    ComPtr<ID3DBlob> code, error;
    const auto hr = D3DCompile(windowsillShaderSource, sizeof(windowsillShaderSource), "Windowsill.hlsl",
                               nullptr, nullptr, entry, profile,
                               D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code,
                               &error);
    if (FAILED(hr))
    {
        spdlog::error("Shader {}: {}", entry,
                      error ? static_cast<const char*>(error->GetBufferPointer()) : "no diagnostics");
        return {};
    }
    return code;
}
} // namespace
// Create device resources and the isolated pipeline state.
bool RenderDevice::Initialize(ID3D11Device* source, const Config& settings)
{
    device = source;
    device->GetImmediateContext(&context);
    ComPtr<ID3D11Device1> device1;
    if (!Check(device.As(&device1), "D3D11.1 device") || !Check(context.As(&context1), "D3D11.1 context"))
    {
        return false;
    }
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (!Check(device1->CreateDeviceContextState(0, levels, 2, D3D11_SDK_VERSION, __uuidof(ID3D11Device),
                                                 nullptr, &isolatedState),
               "Create isolated pipeline"))
    {
        return false;
    }
    return CreateShaders() && CreateConstants() && SetAnisotropy(settings.anisotropy) && CreateFixedSamplers() &&
           CreatePipelineStates();
}

// Compile and create the shaders for each rendering and aperture pass.
bool RenderDevice::CreateShaders()
{
    vertexCode = Compile("VS", "vs_5_0");
    skinnedCode = Compile("SkinnedVS", "vs_5_0");
    auto water = Compile("WaterPS", "ps_5_0");
    auto scene = Compile("ScenePS", "ps_5_0");
    auto lodScene = Compile("LODScenePS", "ps_5_0");
    auto copyDepth = Compile("CopySceneryDepthPS", "ps_5_0");
    auto glass = Compile("GlassPS", "ps_5_0");
    auto skyVertex = Compile("SkyVS", "vs_5_0"), skyPixel = Compile("SkyPS", "ps_5_0"),
         entry = Compile("EntryPS", "ps_5_0");
    auto shadowCode = Compile("ShadowPS", "ps_5_0");
    auto particleVertex = Compile("ParticleVS", "vs_5_0"), particlePixel = Compile("ParticlePS", "ps_5_0");
    // Report the compiler diagnostics for either aperture pass.
    const auto createApertureShader = [&](const char* entry, ID3D11ComputeShader** shader)
    {
        ComPtr<ID3DBlob> apertureCode, apertureErrors;
        if (!Check(CompileTextureAperture(&apertureCode, &apertureErrors, entry), entry))
        {
            if (apertureErrors)
            {
                spdlog::error("{}", static_cast<const char*>(apertureErrors->GetBufferPointer()));
            }
            return false;
        }
        return Check(device->CreateComputeShader(apertureCode->GetBufferPointer(), apertureCode->GetBufferSize(),
                                                  nullptr, shader), entry);
    };
    if (!createApertureShader("MakeMask", &apertureCS) ||
        !createApertureShader("ClassifyAtlas", &apertureAtlasCS) ||
        !createApertureShader("ClassifyStainedGlass", &stainedGlassCS))
    {
        return false;
    }
    if (!vertexCode || !scene || !lodScene || !copyDepth || !glass || !skyVertex || !skyPixel || !entry || !shadowCode ||
        !particleVertex || !particlePixel || !skinnedCode || !water)
    {
        return false;
    }
    if (!Check(device->CreateVertexShader(particleVertex->GetBufferPointer(), particleVertex->GetBufferSize(),
                                          nullptr, &particleVS),
               "Weather vertex shader") ||
        !Check(device->CreatePixelShader(particlePixel->GetBufferPointer(), particlePixel->GetBufferSize(),
                                         nullptr, &particlePS),
               "Weather pixel shader"))
    {
        return false;
    }
    if (!Check(device->CreatePixelShader(shadowCode->GetBufferPointer(), shadowCode->GetBufferSize(), nullptr,
                                         &shadowPS),
               "Shadow shader"))
    {
        return false;
    }
    if (!Check(device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(),
                                          nullptr, &vertex),
               "Vertex shader") ||
        !Check(device->CreateVertexShader(skinnedCode->GetBufferPointer(), skinnedCode->GetBufferSize(),
                                         nullptr, &skinnedVS), "Skinned vertex shader") ||
        !Check(device->CreatePixelShader(water->GetBufferPointer(), water->GetBufferSize(), nullptr, &waterPS),
               "Water shader") ||
        !Check(
            device->CreatePixelShader(scene->GetBufferPointer(), scene->GetBufferSize(), nullptr, &scenePS),
            "Scene shader") ||
        !Check(device->CreatePixelShader(lodScene->GetBufferPointer(), lodScene->GetBufferSize(), nullptr,
                                         &lodScenePS),
               "Scene LOD shader") ||
        !Check(device->CreatePixelShader(copyDepth->GetBufferPointer(), copyDepth->GetBufferSize(), nullptr,
                                         &copyDepthPS),
               "Exterior depth copy shader") ||
        !Check(
            device->CreatePixelShader(glass->GetBufferPointer(), glass->GetBufferSize(), nullptr, &glassPS),
            "Glass shader") ||
        !Check(
            device->CreatePixelShader(entry->GetBufferPointer(), entry->GetBufferSize(), nullptr, &entryPS),
            "Entry plane shader"))
    {
        return false;
    }
    if (!Check(device->CreateVertexShader(skyVertex->GetBufferPointer(), skyVertex->GetBufferSize(), nullptr,
                                          &skyVS),
               "Sky vertex shader") ||
        !Check(device->CreatePixelShader(skyPixel->GetBufferPointer(), skyPixel->GetBufferSize(), nullptr,
                                         &skyPS),
               "Sky pixel shader"))
    {
        return false;
    }
    return true;
}

// Allocate the dynamic buffer for per-draw shader constants.
bool RenderDevice::CreateConstants()
{
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(RenderParams);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (!Check(device->CreateBuffer(&cb, nullptr, &constants), "Constant buffer"))
    {
        return false;
    }
    cb.ByteWidth = sizeof(Mat4) * maxSkinBones;
    return Check(device->CreateBuffer(&cb, nullptr, &skinConstants), "Skin palette constant buffer");
}

// Build a complete sampler set before replacing the active material samplers.
bool RenderDevice::SetAnisotropy(unsigned value)
{
    if (activeAnisotropy == value)
    {
        return true;
    }
    decltype(samplers) updated;
    D3D11_SAMPLER_DESC sm{};
    sm.Filter = D3D11_FILTER_ANISOTROPIC;
    sm.MaxAnisotropy = value;
    sm.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sm.MaxLOD = D3D11_FLOAT32_MAX;
    sm.ComparisonFunc = D3D11_COMPARISON_NEVER;
    for (unsigned i = 0; i < 4; ++i)
    {
        sm.AddressU = i & 2 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
        sm.AddressV = i & 1 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
        if (!Check(device->CreateSamplerState(&sm, &updated[i]), "Surface sampler"))
        {
            return false;
        }
    }
    samplers = std::move(updated);
    activeAnisotropy = value;
    return true;
}

// Create the samplers for aperture detection, composition, and shadows.
bool RenderDevice::CreateFixedSamplers()
{
    D3D11_SAMPLER_DESC sm{};
    sm.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sm.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sm.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sm.MaxAnisotropy = 1;
    sm.MaxLOD = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        sm.AddressU = i & 2 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
        sm.AddressV = i & 1 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
        if (!Check(device->CreateSamplerState(&sm, &apertureSamplers[i]), "Aperture sampler"))
        {
            return false;
        }
    }
    sm.MaxLOD = D3D11_FLOAT32_MAX;
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (!Check(device->CreateSamplerState(&sm, &screenSampler), "Screen sampler"))
    {
        return false;
    }
    sm.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sm.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (!Check(device->CreateSamplerState(&sm, &shadowSampler), "Shadow comparison sampler"))
    {
        return false;
    }
    return true;
}

// Create the rasterizer, depth, and blend states used by the draw passes.
bool RenderDevice::CreatePipelineStates()
{
    auto rs = ExteriorRasterizer();
    if (!Check(device->CreateRasterizerState(&rs, &raster), "Rasterizer"))
    {
        return false;
    }
    rs = ExteriorRasterizer(true);
    if (!Check(device->CreateRasterizerState(&rs, &decalRaster), "Decal rasterizer"))
    {
        return false;
    }
    rs.ScissorEnable = true;
    if (!Check(device->CreateRasterizerState(&rs, &decalWindowRaster), "Window decal rasterizer"))
    {
        return false;
    }
    rs = ExteriorRasterizer();
    rs.ScissorEnable = true;
    if (!Check(device->CreateRasterizerState(&rs, &windowRaster), "Window rasterizer"))
    {
        return false;
    }
    rs.CullMode = D3D11_CULL_BACK;
    if (!Check(device->CreateRasterizerState(&rs, &singleSidedWindowRaster), "Single-sided scenery rasterizer"))
    {
        return false;
    }
    rs = ExteriorRasterizer(true, D3D11_CULL_BACK);
    rs.ScissorEnable = true;
    if (!Check(device->CreateRasterizerState(&rs, &singleSidedDecalWindowRaster),
               "Single-sided scenery decal rasterizer"))
    {
        return false;
    }
    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = true;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (!Check(device->CreateDepthStencilState(&ds, &depthWrite), "Depth write"))
    {
        return false;
    }
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (!Check(device->CreateDepthStencilState(&ds, &depthRead), "Transparent depth test"))
    {
        return false;
    }
    ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    if (!Check(device->CreateDepthStencilState(&ds, &exteriorDepthWrite), "Reversed exterior depth write"))
    {
        return false;
    }
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (!Check(device->CreateDepthStencilState(&ds, &exteriorDepthRead), "Reversed transparent depth test"))
    {
        return false;
    }
    ds.DepthEnable = false;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (!Check(device->CreateDepthStencilState(&ds, &depthOff), "Depth off"))
    {
        return false;
    }
    D3D11_BLEND_DESC bs{};
    auto& b = bs.RenderTarget[0];
    b.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (!Check(device->CreateBlendState(&bs, &opaque), "Opaque blend"))
    {
        return false;
    }
    b.BlendEnable = true;
    b.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    b.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    b.BlendOp = D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D11_BLEND_ONE;
    b.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    if (!Check(device->CreateBlendState(&bs, &blend), "Transparent blend"))
    {
        return false;
    }
    // Scene alpha belongs to the engine and may be read by later effects.
    b.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN |
                              D3D11_COLOR_WRITE_ENABLE_BLUE;
    return Check(device->CreateBlendState(&bs, &glassBlend), "Scene color blend");
}

// Apply the retained surface's sidedness independently of its overlay bias.
ID3D11RasterizerState* RenderDevice::SceneryRasterizer(const Draw& draw) const
{
    if (draw.cullExteriorBackFaces)
    {
        return draw.decal ? singleSidedDecalWindowRaster.Get() : singleSidedWindowRaster.Get();
    }
    return draw.decal ? decalWindowRaster.Get() : windowRaster.Get();
}

// Recreate private targets only when the color allocation changes.
bool RenderDevice::Resize(unsigned colorWidth, unsigned colorHeight, unsigned sampleScale)
{
    const unsigned scale = ExteriorSampleScale(colorWidth, colorHeight, sampleScale);
    if (colorWidth == width && colorHeight == height && sceneWidth == colorWidth * scale &&
        sceneHeight == colorHeight * scale && sceneTexture && sceneSRV && sceneRTV && depthDSV && depthSRV &&
        entrySRV && entryRTV)
    {
        return true;
    }
    sceneRTV.Reset();
    sceneSRV.Reset();
    sceneTexture.Reset();
    depthDSV.Reset();
    sceneryDepthCopySRV.Reset();
    sceneryDepthCopyRTV.Reset();
    depthSRV.Reset();
    depthTexture.Reset();
    width = colorWidth;
    height = colorHeight;
    sceneWidth = width * scale;
    sceneHeight = height * scale;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = sceneWidth;
    desc.Height = sceneHeight;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.SampleDesc = {1, 0};
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (!Check(device->CreateTexture2D(&desc, nullptr, &sceneTexture), "Exterior texture") ||
        !Check(device->CreateRenderTargetView(sceneTexture.Get(), nullptr, &sceneRTV), "Exterior RTV") ||
        !Check(device->CreateShaderResourceView(sceneTexture.Get(), nullptr, &sceneSRV), "Exterior SRV"))
    {
        return false;
    }
    entryRTV.Reset();
    entrySRV.Reset();
    entryTexture.Reset();
    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.Width = width;
    desc.Height = height;
    if (!Check(device->CreateTexture2D(&desc, nullptr, &entryTexture), "Window entry planes") ||
        !Check(device->CreateRenderTargetView(entryTexture.Get(), nullptr, &entryRTV), "Window entry RTV") ||
        !Check(device->CreateShaderResourceView(entryTexture.Get(), nullptr, &entrySRV), "Window entry SRV"))
    {
        return false;
    }
    desc.Width = sceneWidth;
    desc.Height = sceneHeight;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R32_FLOAT;
    srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    if (!Check(device->CreateTexture2D(&desc, nullptr, &depthTexture), "Exterior depth") ||
        !Check(device->CreateDepthStencilView(depthTexture.Get(), &dsv, &depthDSV), "Exterior DSV") ||
        !Check(device->CreateShaderResourceView(depthTexture.Get(), &srv, &depthSRV), "Exterior depth SRV"))
    {
        return false;
    }
    spdlog::info("Scene color allocation: {} x {}; exterior: {} x {} ({} spatial samples per pixel)",
                 width, height, sceneWidth, sceneHeight, scale * scale);
    return true;
}

// Allocate sampleable depth for passes that also write to the exterior depth buffer.
bool RenderDevice::PrepareSceneryDepthCopy()
{
    if (sceneryDepthCopySRV)
    {
        return true;
    }
    D3D11_TEXTURE2D_DESC desc{};
    depthTexture->GetDesc(&desc);
    desc.Format = DXGI_FORMAT_R32_FLOAT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> copy;
    return Check(device->CreateTexture2D(&desc, nullptr, &copy), "Exterior depth copy") &&
           Check(device->CreateRenderTargetView(copy.Get(), nullptr, &sceneryDepthCopyRTV),
                 "Exterior depth copy RTV") &&
           Check(device->CreateShaderResourceView(copy.Get(), nullptr, &sceneryDepthCopySRV),
                 "Exterior depth copy SRV");
}

// Draw a depth copy in the window scissor. D3D11 resource copies of depth require the entire surface.
ID3D11ShaderResourceView* RenderDevice::CopySceneryDepth()
{
    if (!PrepareSceneryDepthCopy())
    {
        return nullptr;
    }
    auto* target = sceneryDepthCopyRTV.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetDepthStencilState(depthOff.Get(), 0);
    context->OMSetBlendState(opaque.Get(), nullptr, ~0u);
    context->RSSetState(windowRaster.Get());
    context->IASetInputLayout(nullptr);
    context->VSSetShader(skyVS.Get(), nullptr, 0);
    context->PSSetShader(copyDepthPS.Get(), nullptr, 0);
    auto* source = depthSRV.Get();
    context->PSSetShaderResources(6, 1, &source);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* empty = nullptr;
    context->PSSetShaderResources(6, 1, &empty);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    return sceneryDepthCopySRV.Get();
}
} // namespace ws
