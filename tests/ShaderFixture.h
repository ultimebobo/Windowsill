// Declare the shared WARP fixture used by the shader regression suites.
#pragma once
#include "D3DTestSupport.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include "windows/TextureAperture.h"
#include <d3d11shader.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <fstream>
#include "config/Aperture.h"
#include "WindowCoverage.h"
#include "geometry/EffectAnimation.h"
#include "geometry/Billboard.h"
#include "core/PortalMath.h"
#include "environment/Environment.h"
#include "geometry/HostGeometry.h"
#include "geometry/GeometryRanges.h"
#include "geometry/GeometryPolicy.h"
#include "rendering/ProjectionPolicy.h"
#include "windows/FacadeMapping.h"
#include "geometry/SurfacePolicy.h"

namespace shader_test
{
using Microsoft::WRL::ComPtr;
using namespace ws;
using test::CheckD3D;
using test::Require;
using Params = RenderParams;
struct Texture
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11RenderTargetView> rtv;
};
// One suite owns a WARP pipeline; named scenarios preserve its authored render sequence.
class ShaderFixture final : public test::SoftwareDevice
{
  public:
    explicit ShaderFixture(const char* profilePath);
    void CheckHostClipping();
    // Verify depth parallax through a window with facade clipping.
    void CheckExteriorViewPosition();
    void CheckTwoSidedScenery();
    void CheckGlassOcclusion();
    // Verify pane coverage with native depth and a renderer-supplied conventional depth view.
    void CheckRoomDepthCompatibility();
    void CheckJitteredPaneDepth();
    // Verify that camera distance cannot make neighboring surfaces pass the pane depth test.
    void CheckPerspectivePaneOcclusion();
    // Verify scene color and occlusion when depth uses a reduced viewport.
    void CheckSceneComposition();
    void CheckStereoComposition();
    void CheckWindowBorderCoverage();
    void CheckProfileMasks();
    void CheckGlassReflections();
    void CheckGlassColorAndRetention();
    void CheckLighting();
    void CheckShadowFiltering();
    void CheckMaterialsAndSky();
    void CheckRetainedLod();
    void CheckEffectsAndTerrain();
    void CheckDistantDepth();
    void CheckSpatialResolve();
    void CheckWeatherSprites();
    void CheckHostContext();
    void CheckIndividualWindowViews();

  private:
    void CreateShadersAndLayout();
    void CreateGeometryAndParameters();
    void CreateMaterialsAndTargets();
    void BindInitialPipeline();
    void UploadParameters();
    Texture MakeTexture(DXGI_FORMAT format, unsigned w, unsigned h, const void* pixels, unsigned pitch,
                        bool target = false);
    std::array<unsigned char, 4> ReadPixel(unsigned x, unsigned y = 32);
    std::vector<unsigned char> ReadImage();
    void Composite(ID3D11ShaderResourceView* pane, ID3D11ShaderResourceView* gameDepth,
                   bool keepOriginal = false);
    void DrawScene(ID3D11ShaderResourceView* source = nullptr);
    std::array<unsigned char, 4> DrawLitScene();
    const char* profilePath;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11VertexShader> skyVS;
    ComPtr<ID3D11VertexShader> particleVS;
    ComPtr<ID3D11PixelShader> scenePS;
    ComPtr<ID3D11PixelShader> glassPS;
    ComPtr<ID3D11PixelShader> skyPS;
    ComPtr<ID3D11PixelShader> entryPS;
    ComPtr<ID3D11PixelShader> shadowPS;
    ComPtr<ID3D11PixelShader> particlePS;
    ComPtr<ID3D11Buffer> vb;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11SamplerState> apertureSampler;
    ComPtr<ID3D11SamplerState> comparisonSampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilView> shadowDSV;
    ComPtr<ID3D11ShaderResourceView> shadowSRV;
    ComPtr<ID3D11DepthStencilState> shadowState;
    Texture diffuse;
    Texture glass;
    Texture lead;
    Texture tinted;
    Texture masked;
    Texture wood;
    Texture depthMatch;
    Texture depthFront;
    Texture depthBehind;
    Texture exterior;
    Texture output;
    Texture entries;
    Texture aperture;
    Params params, beforeLighting;
    HostVolume host;
    D3D11_SAMPLER_DESC sd{}, apertureDesc{};
    D3D11_DEPTH_STENCIL_DESC shadowStateDesc{};
    D3D11_VIEWPORT viewport{};
    Mat4 stableLens;
    ID3D11RenderTargetView* target{};
    ID3D11ShaderResourceView* tex{};
    ID3D11ShaderResourceView* entryDepth{};
    ID3D11ShaderResourceView* nullView{};
    ID3D11ShaderResourceView* apertureView{};
    ID3D11SamplerState* apertureSampling{};
    static constexpr float blue[]{0, 0, 1, 1};
    static constexpr float front = .25f;
};
} // namespace shader_test
