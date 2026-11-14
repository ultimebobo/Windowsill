// Declare the D3D11 resources used by the window renderer.
#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"

namespace ws
{
// Device-wide resources and size-dependent render targets; no scene scheduling.
struct RenderDevice
{
    // Allocate device-wide shaders, states, and bindings.
    bool Initialize(ID3D11Device* device, const Config& settings);
    // Size the private surfaces to the main color allocation.
    bool Resize(unsigned width, unsigned height, unsigned sampleScale);

  private:
    // Compile and create the render shaders.
    bool CreateShaders();
    // Allocate the per-draw constant buffer.
    bool CreateConstants();
    // Create the material and screen-space samplers.
    bool CreateSamplers(const Config& settings);
    // Create rasterization, depth, and blend states.
    bool CreatePipelineStates();

  public:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext1> context1;
    ComPtr<ID3DDeviceContextState> isolatedState;
    ComPtr<ID3D11VertexShader> vertex, skyVS, particleVS;
    ComPtr<ID3D11PixelShader> scenePS, glassPS, skyPS, entryPS, shadowPS, particlePS;
    ComPtr<ID3D11ComputeShader> apertureCS, apertureEnvironmentMaskCS;
    ComPtr<ID3DBlob> vertexCode;
    ComPtr<ID3D11Buffer> constants;
    std::array<ComPtr<ID3D11SamplerState>, 4> samplers;
    std::array<ComPtr<ID3D11SamplerState>, 4> apertureSamplers;
    ComPtr<ID3D11SamplerState> screenSampler, shadowSampler;
    ComPtr<ID3D11RasterizerState> raster, decalRaster, windowRaster, decalWindowRaster;
    ComPtr<ID3D11DepthStencilState> depthWrite, depthRead, depthOff;
    ComPtr<ID3D11DepthStencilState> exteriorDepthWrite, exteriorDepthRead;
    ComPtr<ID3D11BlendState> opaque, blend, glassBlend;
    ComPtr<ID3D11Texture2D> sceneTexture, depthTexture, entryTexture;
    ComPtr<ID3D11RenderTargetView> sceneRTV, entryRTV;
    ComPtr<ID3D11ShaderResourceView> sceneSRV, entrySRV;
    ComPtr<ID3D11DepthStencilView> depthDSV;
    ComPtr<ID3D11ShaderResourceView> depthSRV;
    unsigned width{}, height{}, sceneWidth{}, sceneHeight{};
};
} // namespace ws
