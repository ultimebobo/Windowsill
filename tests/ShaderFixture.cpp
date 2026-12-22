// Compile the production renderer shaders and set up their WARP test pipeline.
#include "ShaderFixture.h"
#include "WindowsillShaderSource.h"
namespace shader_test
{
namespace
{
// Compile a production shader entry point and report compiler diagnostics.
ComPtr<ID3DBlob> Compile(const char* entry, const char* profile)
{
    ComPtr<ID3DBlob> code, error;
    const auto hr = D3DCompile(windowsillShaderSource, sizeof(windowsillShaderSource), "Windowsill.hlsl",
                               nullptr, nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code,
                               &error);
    if (FAILED(hr) && error)
    {
        std::cerr << static_cast<const char*>(error->GetBufferPointer());
    }
    CheckD3D(hr);
    return code;
}
} // namespace
// Initialize the device resources shared by the rendering scenarios.
ShaderFixture::ShaderFixture(const char* profilePath) : profilePath(profilePath)
{
    CreateShadersAndLayout();
    CreateGeometryAndParameters();
    CreateMaterialsAndTargets();
    BindInitialPipeline();
}
// Create the shaders and verify the layout of the production constant buffer.
void ShaderFixture::CreateShadersAndLayout()
{
    auto vsCode = Compile("VS", "vs_5_0"), sceneCode = Compile("ScenePS", "ps_5_0"),
         glassCode = Compile("GlassPS", "ps_5_0");
    auto skyVSCode = Compile("SkyVS", "vs_5_0"), skyPSCode = Compile("SkyPS", "ps_5_0");
    auto particleVSCode = Compile("ParticleVS", "vs_5_0"), particlePSCode = Compile("ParticlePS", "ps_5_0");

    CheckD3D(device->CreateVertexShader(particleVSCode->GetBufferPointer(), particleVSCode->GetBufferSize(),
                                        nullptr, &particleVS));
    CheckD3D(device->CreatePixelShader(particlePSCode->GetBufferPointer(), particlePSCode->GetBufferSize(),
                                       nullptr, &particlePS));
    auto entryCode = Compile("EntryPS", "ps_5_0");
    auto shadowCode = Compile("ShadowPS", "ps_5_0");
    ComPtr<ID3D11ShaderReflection> reflection;
    CheckD3D(
        D3DReflect(sceneCode->GetBufferPointer(), sceneCode->GetBufferSize(), IID_PPV_ARGS(&reflection)));
    auto* reflectedParams = reflection->GetConstantBufferByName("Params");
    D3D11_SHADER_BUFFER_DESC reflectedDesc{};
    CheckD3D(reflectedParams->GetDesc(&reflectedDesc));
    Require(reflectedDesc.Size == sizeof(Params), "CPU/HLSL lighting constant buffer size mismatch");
    const std::pair<const char*, std::size_t> offsets[]{
        {"DirectionalAmbient", offsetof(Params, directionalAmbient)},
        {"ImageSpace", offsetof(Params, imageSpace)},
        {"FogNear", offsetof(Params, fogNear)},
        {"ShadowView", offsetof(Params, shadowView)},
        {"Shadow", offsetof(Params, shadow)},
        {"PreviousShadowView", offsetof(Params, previousShadowView)},
        {"ShadowBlend", offsetof(Params, shadowBlend)},
        {"SceneOriginX", offsetof(Params, sceneOriginX)},
        {"ExteriorDepthParams", offsetof(Params, exteriorDepth)},
        {"ExteriorClipPlane", offsetof(Params, exteriorClipPlane)},
        {"DepthJitter", offsetof(Params, depthJitter)},
        {"ApertureCenter", offsetof(Params, apertureCenter)},
        {"ApertureRight", offsetof(Params, apertureRight)},
        {"LandscapeLayers", offsetof(Params, landscapeLayers)},
        {"TerrainLODWorld", offsetof(Params, terrainLODWorld)},
        {"TerrainLODRange", offsetof(Params, terrainLODRange)}};
    for (auto [name, offset] : offsets)
    {
        D3D11_SHADER_VARIABLE_DESC d{};
        CheckD3D(reflectedParams->GetVariableByName(name)->GetDesc(&d));
        Require(d.StartOffset == offset, "CPU/HLSL lighting parameter offset mismatch");
    }
    CheckD3D(device->CreatePixelShader(shadowCode->GetBufferPointer(), shadowCode->GetBufferSize(), nullptr,
                                       &shadowPS));
    CheckD3D(device->CreatePixelShader(entryCode->GetBufferPointer(), entryCode->GetBufferSize(), nullptr,
                                       &entryPS));

    CheckD3D(device->CreateVertexShader(skyVSCode->GetBufferPointer(), skyVSCode->GetBufferSize(), nullptr,
                                        &skyVS));
    CheckD3D(device->CreatePixelShader(skyPSCode->GetBufferPointer(), skyPSCode->GetBufferSize(), nullptr,
                                       &skyPS));

    CheckD3D(device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs));
    CheckD3D(device->CreatePixelShader(sceneCode->GetBufferPointer(), sceneCode->GetBufferSize(), nullptr,
                                       &scenePS));
    CheckD3D(device->CreatePixelShader(glassCode->GetBufferPointer(), glassCode->GetBufferSize(), nullptr,
                                       &glassPS));
    D3D11_INPUT_ELEMENT_DESC elements[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    CheckD3D(
        device->CreateInputLayout(elements, 6, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &layout));
}
// Allocate a test quad and initialize its per-draw parameters.
void ShaderFixture::CreateGeometryAndParameters()
{
    const float verts[]{-1, -1, .5, 1, 0, 1, -1, 1, .5, 1, 0, 0, 1, 1,  .5, 1, 1, 0,
                        -1, -1, .5, 1, 0, 1, 1,  1, .5, 1, 1, 0, 1, -1, .5, 1, 1, 1};
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(verts);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vi{verts, 0, 0};
    CheckD3D(device->CreateBuffer(&bd, &vi, &vb));
    params.settings = {1, 0, 0, 0};
    params.viewport = {1.f / 64, 1.f / 64, .00001f, 1};
    params.material.z = 2;
    params.camera = {0, 0, -1, 0};
    params.ambient = {1, 1, 1, 0};
    params.sunDirection = {0, 0, 1, 0};
    params.fog = {10000, 50000, 1, 0};
    params.quality.z = 1;
    params.glass = {1, 0, 0, .18f};
    params.reflection.w = 0;
    host = MakeHostVolume(Mat4::Identity(), {-2, -2, .55f}, {2, 2, .7f}, 0);
    params.hostVolume = host.worldToBox;
    params.hostClipping.x = 1;
    bd.ByteWidth = sizeof(params);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA ci{&params, 0, 0};
    CheckD3D(device->CreateBuffer(&bd, &ci, &cb));
}
// Create small material textures, depth samples, and render targets.
void ShaderFixture::CreateMaterialsAndTargets()
{
    const unsigned color[]{0xff0000ff, 0xff00ff00}, white = 0xffffffff, black = 0xff000000,
                                                    darkTint = 0x00181818, maskAlpha = 0x00ffffff,
                                                    brownWood = 0xff204080;
    diffuse = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, color, 8),
    glass = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &white, 4),
    lead = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &black, 4);
    tinted = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &darkTint, 4),
    masked = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &maskAlpha, 4);
    wood = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &brownWood, 4);
    float depth = .5f, front = .25f, behind = .75f;
    depthMatch = MakeTexture(DXGI_FORMAT_R32_FLOAT, 1, 1, &depth, 4),
    depthFront = MakeTexture(DXGI_FORMAT_R32_FLOAT, 1, 1, &front, 4),
    depthBehind = MakeTexture(DXGI_FORMAT_R32_FLOAT, 1, 1, &behind, 4);
    exterior = MakeTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, 64, 64, nullptr, 0, true),
    output = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, nullptr, 0, true);
    entries = MakeTexture(DXGI_FORMAT_R32G32B32A32_FLOAT, 64, 64, nullptr, 0, true);
    D3D11_TEXTURE2D_DESC stagingDesc{};
    output.texture->GetDesc(&stagingDesc);
    stagingDesc.BindFlags = 0;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    CheckD3D(device->CreateTexture2D(&stagingDesc, nullptr, &staging));
}
// Bind the shared test geometry, samplers, shaders, and output state.
void ShaderFixture::BindInitialPipeline()
{
    sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    CheckD3D(device->CreateSamplerState(&sd, &sampler));
    apertureDesc = sd;
    apertureDesc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    apertureDesc.MaxLOD = 0;
    CheckD3D(device->CreateSamplerState(&apertureDesc, &apertureSampler));
    apertureSampling = apertureSampler.Get();
    context->PSSetSamplers(3, 1, &apertureSampling);
    auto comparisonDesc = sd;
    comparisonDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    comparisonDesc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    CheckD3D(device->CreateSamplerState(&comparisonDesc, &comparisonSampler));
    auto* comparisonSampling = comparisonSampler.Get();
    context->PSSetSamplers(4, 1, &comparisonSampling);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = true;
    CheckD3D(device->CreateRasterizerState(&rd, &raster));
    D3D11_BLEND_DESC blendDesc{};
    auto& b = blendDesc.RenderTarget[0];
    b.BlendEnable = true;
    b.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    b.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    b.BlendOp = D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D11_BLEND_ONE;
    b.DestBlendAlpha = D3D11_BLEND_ZERO;
    b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    b.RenderTargetWriteMask = 15;
    CheckD3D(device->CreateBlendState(&blendDesc, &blend));
    context->IASetInputLayout(layout.Get());
    UINT stride = 24, offset = 0;
    auto* rawVB = vb.Get();
    context->IASetVertexBuffers(0, 1, &rawVB, &stride, &offset);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs.Get(), nullptr, 0);
    auto* rawCB = cb.Get();
    context->VSSetConstantBuffers(0, 1, &rawCB);
    context->PSSetConstantBuffers(0, 1, &rawCB);
    auto* rawSampler = sampler.Get();
    context->PSSetSamplers(0, 1, &rawSampler);
    context->PSSetSamplers(1, 1, &rawSampler);
    context->PSSetSamplers(2, 1, &rawSampler);
    auto repeatingDescription = sd;
    repeatingDescription.AddressU = repeatingDescription.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    ComPtr<ID3D11SamplerState> repeatingSampler;
    CheckD3D(device->CreateSamplerState(&repeatingDescription, &repeatingSampler));
    auto* repeating = repeatingSampler.Get();
    context->PSSetSamplers(5, 1, &repeating);
    context->PSSetSamplers(6, 1, &repeating);
    context->RSSetState(raster.Get());
    viewport = {0, 0, 64, 64, 0, 1};
    context->RSSetViewports(1, &viewport);
    target = exterior.rtv.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->PSSetShader(scenePS.Get(), nullptr, 0);
    entryDepth = depthMatch.srv.Get();
    context->PSSetShaderResources(2, 1, &entryDepth);
}

// Allocate a texture with optional initial pixels and a render-target view.
Texture ShaderFixture::MakeTexture(DXGI_FORMAT format, unsigned w, unsigned h, const void* pixels,
                                   unsigned pitch, bool target)
{
    Texture t;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = format;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (target ? D3D11_BIND_RENDER_TARGET : 0);
    d.Usage = D3D11_USAGE_DEFAULT;
    D3D11_SUBRESOURCE_DATA init{pixels, pitch, 0};
    CheckD3D(device->CreateTexture2D(&d, pixels ? &init : nullptr, &t.texture));
    CheckD3D(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.srv));
    if (target)
    {
        CheckD3D(device->CreateRenderTargetView(t.texture.Get(), nullptr, &t.rtv));
    }
    return t;
}

// Read one RGBA pixel from the composited output.
std::array<unsigned char, 4> ShaderFixture::ReadPixel(unsigned x, unsigned y)
{
    context->CopyResource(staging.Get(), output.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    CheckD3D(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m));
    std::array<unsigned char, 4> p{};
    std::memcpy(p.data(), static_cast<unsigned char*>(m.pData) + y * m.RowPitch + x * 4, 4);
    context->Unmap(staging.Get(), 0);
    return p;
}

// Blend the rendered exterior through the test pane using the supplied room depth.
void ShaderFixture::Composite(ID3D11ShaderResourceView* pane, ID3D11ShaderResourceView* gameDepth,
                              bool keepOriginal)
{
    target = output.rtv.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    if (!keepOriginal)
    {
        context->ClearRenderTargetView(target, blue);
    }
    context->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
    context->PSSetShader(glassPS.Get(), nullptr, 0);
    ID3D11ShaderResourceView* views[]{pane, exterior.srv.Get(), gameDepth};
    context->PSSetShaderResources(0, 3, views);
    context->Draw(6, 0);
}

// Draw a textured quad into the exterior render target.
void ShaderFixture::DrawScene(ID3D11ShaderResourceView* source)
{
    ID3D11ShaderResourceView* nullSRV = nullptr;
    context->PSSetShaderResources(1, 1, &nullSRV);
    target = exterior.rtv.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    const float clear[]{0, 0, 0, 0};
    context->ClearRenderTargetView(target, clear);
    context->OMSetBlendState(nullptr, nullptr, ~0u);
    context->PSSetShader(scenePS.Get(), nullptr, 0);
    params.model.m[2][3] = .25f;
    UploadParameters();
    auto* t = source ? source : diffuse.srv.Get();
    context->PSSetShaderResources(0, 1, &t);
    context->Draw(6, 0);
    params.model = Mat4::Identity();
    UploadParameters();
}

// Read the complete composited RGBA image.
std::vector<unsigned char> ShaderFixture::ReadImage()
{
    context->CopyResource(staging.Get(), output.texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    CheckD3D(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::vector<unsigned char> result(64 * 64 * 4);
    for (unsigned y = 0; y < 64; ++y)
    {
        std::memcpy(result.data() + y * 64 * 4,
                    static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch, 64 * 4);
    }
    context->Unmap(staging.Get(), 0);
    return result;
}
// Render a lit quad and return its composited center pixel.
std::array<unsigned char, 4> ShaderFixture::DrawLitScene()
{
    DrawScene(glass.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    return ReadPixel(32);
}
// Upload the current shader constants to the device.
void ShaderFixture::UploadParameters()
{
    context->UpdateSubresource(cb.Get(), 0, nullptr, &params, 0, 0);
}
} // namespace shader_test
