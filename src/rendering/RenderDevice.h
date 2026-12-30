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
    bool Initialize(ID3D11Device* device, const Config& settings, bool deferred = false);
    // Execute recorded work while preserving the game context's bindings.
    bool Submit();
    // Replace material samplers when the requested filtering changes.
    bool SetAnisotropy(unsigned value);
    // Size the private surfaces to the main color allocation.
    bool Resize(unsigned width, unsigned height, unsigned sampleScale);
    // Fill the clear-depth pixels of the bound exterior targets and preserve their depth.
    void DrawExteriorSky();
    // Copy depth through the current viewport and scissor, leaving the next pass to bind its outputs.
    ID3D11ShaderResourceView* CopySceneryDepth();
    // Select the exterior color rasterizer for a retained draw.
    ID3D11RasterizerState* SceneryRasterizer(const Draw& draw) const;

  private:
    // Allocate the sampleable depth copy shared by LOD and water passes.
    bool PrepareSceneryDepthCopy();
    // Create render shaders from embedded bytecode.
    bool CreateShaders();
    // Allocate the per-draw constant buffer.
    bool CreateConstants();
    // Create the fixed aperture, screen, and shadow samplers.
    bool CreateFixedSamplers();
    // Create rasterization, depth, and blend states.
    bool CreatePipelineStates();
    unsigned activeAnisotropy{};

  public:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<ID3D11VertexShader> vertex, skyVS, particleVS, skinnedVS;
    ComPtr<ID3D11PixelShader> scenePS, lodScenePS, glassPS, skyPS, entryPS, shadowPS, particlePS, waterPS;
    ComPtr<ID3D11PixelShader> copyDepthPS;
    ComPtr<ID3D11ComputeShader> apertureCS, apertureAtlasCS, stainedGlassCS;
    ComPtr<ID3DBlob> vertexCode, skinnedCode;
    ComPtr<ID3D11Buffer> constants, skinConstants;
    std::array<ComPtr<ID3D11SamplerState>, 4> samplers;
    std::array<ComPtr<ID3D11SamplerState>, 4> apertureSamplers;
    ComPtr<ID3D11SamplerState> screenSampler, shadowSampler;
    ComPtr<ID3D11RasterizerState> raster, decalRaster, windowRaster, decalWindowRaster;
    ComPtr<ID3D11RasterizerState> singleSidedWindowRaster, singleSidedDecalWindowRaster;
    ComPtr<ID3D11DepthStencilState> depthWrite, depthRead, depthOff;
    ComPtr<ID3D11DepthStencilState> exteriorDepthWrite, exteriorDepthRead;
    ComPtr<ID3D11BlendState> opaque, blend, glassBlend;
    ComPtr<ID3D11Texture2D> sceneTexture, depthTexture, entryTexture;
    ComPtr<ID3D11RenderTargetView> sceneRTV, entryRTV;
    ComPtr<ID3D11ShaderResourceView> sceneSRV, entrySRV;
    ComPtr<ID3D11DepthStencilView> depthDSV;
    ComPtr<ID3D11RenderTargetView> sceneryDepthCopyRTV;
    ComPtr<ID3D11ShaderResourceView> sceneryDepthCopySRV;
    ComPtr<ID3D11ShaderResourceView> depthSRV;
    unsigned width{}, height{}, sceneWidth{}, sceneHeight{};
};
} // namespace ws
