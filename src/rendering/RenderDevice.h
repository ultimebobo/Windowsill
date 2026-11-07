#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"

namespace ws
{
// Device-wide resources and size-dependent render targets; no scene scheduling.
struct RenderDevice
{
    bool Initialize(IDXGISwapChain* swap, const Config& settings);
    bool Initialize(ID3D11Device* device, const Config& settings);
    bool Resize(IDXGISwapChain* swap, unsigned sampleScale);

  private:
    bool CreateShaders();
    bool CreateConstants();
    bool CreateSamplers(const Config& settings);
    bool CreatePipelineStates();

  public:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext1> context1;
    ComPtr<ID3DDeviceContextState> isolatedState;
    ComPtr<ID3D11VertexShader> vertex, skyVS, particleVS;
    ComPtr<ID3D11PixelShader> scenePS, glassPS, skyPS, entryPS, shadowPS, particlePS;
    ComPtr<ID3D11ComputeShader> apertureCS;
    ComPtr<ID3DBlob> vertexCode;
    ComPtr<ID3D11Buffer> constants;
    std::array<ComPtr<ID3D11SamplerState>, 4> samplers;
    std::array<ComPtr<ID3D11SamplerState>, 4> apertureSamplers;
    ComPtr<ID3D11SamplerState> screenSampler, shadowSampler;
    ComPtr<ID3D11RasterizerState> raster, decalRaster, windowRaster, decalWindowRaster;
    ComPtr<ID3D11DepthStencilState> depthWrite, depthRead, depthOff;
    ComPtr<ID3D11DepthStencilState> exteriorDepthWrite, exteriorDepthRead;
    ComPtr<ID3D11BlendState> opaque, blend;
    ComPtr<ID3D11Texture2D> sceneTexture, depthTexture, entryTexture, revealTexture;
    ComPtr<ID3D11RenderTargetView> sceneRTV, entryRTV, revealRTV;
    ComPtr<ID3D11ShaderResourceView> sceneSRV, entrySRV, revealSRV;
    ComPtr<ID3D11DepthStencilView> depthDSV;
    ComPtr<ID3D11ShaderResourceView> depthSRV;
    unsigned width{}, height{}, sceneWidth{}, sceneHeight{};
    static constexpr unsigned revealSize = 1024;
};
} // namespace ws
