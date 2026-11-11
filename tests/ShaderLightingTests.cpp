// Exercise lighting, material effects, weather, and context isolation on WARP.
#include "ShaderFixture.h"
namespace shader_test
{
void ShaderFixture::CheckLighting()
{
    // Mid-gray ambient plus direct light must add in Skyrim's authored space.
    // Decoding each source first incorrectly dims this fixture to about 90/255.
    beforeLighting = params;
    params.material.z = 2;
    params.ambient = {.25f, .25f, .25f, 0};
    params.sunlight = {.25f, .25f, .25f, 0};
    params.lightDirection = {0, 0, -1, 0};
    auto summed = DrawLitScene();
    Require(std::abs(int(summed[0]) - 128) <= 2,
            "Ambient and sunlight were combined in the wrong color space");
    params.shadow.w = 1;
    params.sunlight = {};
    params.directionalAmbient[5] = {.4f, .1f, .05f, 0};
    auto facingAmbient = DrawLitScene();
    Require(facingAmbient[0] > 98 && facingAmbient[0] < 106 && facingAmbient[1] < 28,
            "Weather directional ambient face was ignored");
    params.skyBasis.m[2][2] = -1;
    params.directionalAmbient[4] = {.05f, .1f, .4f, 0};
    auto rotatedAmbient = DrawLitScene();
    Require(rotatedAmbient[2] > 98 && rotatedAmbient[0] < 16,
            "Directional ambient did not follow portal orientation");
    params = beforeLighting;
    params.material.z = 2;
    params.ambient = {.25f, .25f, .25f, 0};
    params.sunlight = {};
    params.imageSpace.w = .5f;
    auto graded = DrawLitScene();
    Require(std::abs(int(graded[0]) - 32) <= 2, "Exterior image-space brightness ignored");
    params.imageSpace.w = 1;
    params.imageGrade.y = 1;
    params.imageTint = {0, 1, 0, 0};
    graded = DrawLitScene();
    Require(graded[1] > 60 && graded[0] < 2 && graded[2] < 2, "Exterior weather tint ignored");
    params.imageGrade = {1, 0, 0, 0};
    graded = DrawLitScene();
    Require(std::abs(int(graded[0]) - 51) <= 2, "Skyrim Reinhard white coefficient interpreted incorrectly");
    params.imageGrade = {1, 0, 1, 0};
    params.ambient = {.01f, .01f, .01f, 0};
    auto nightScene = DrawLitScene();
    Require(nightScene[0] <= 3, "Night lighting retained a daylight floor");

    params.ambient = {.45f, .45f, .45f, 0};
    params.imageSpace.w = 3;
    const auto bright = DrawLitScene();
    params.ambient = {.75f, .75f, .75f, 0};
    const auto brighter = DrawLitScene();
    Require(bright[0] > 220 && brighter[0] < 255 && brighter[0] > bright[0] + 6 &&
                bright[0] == bright[1] && bright[1] == bright[2],
            "high exposure clipped distinct neutral texture values to the same white");
}

void ShaderFixture::CheckShadowFiltering()
{
    // Render the production alpha-tested shadow pass, then light a receiver behind
    // it. Transparent foliage texels must admit light; opaque texels must shadow.
    D3D11_TEXTURE2D_DESC shadowDesc{};
    shadowDesc.Width = shadowDesc.Height = 64;
    shadowDesc.MipLevels = shadowDesc.ArraySize = shadowDesc.SampleDesc.Count = 1;
    shadowDesc.Format = DXGI_FORMAT_R32_TYPELESS;
    shadowDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> shadowTex;
    CheckD3D(device->CreateTexture2D(&shadowDesc, nullptr, &shadowTex));
    D3D11_DEPTH_STENCIL_VIEW_DESC shadowDSVDesc{};
    shadowDSVDesc.Format = DXGI_FORMAT_D32_FLOAT;
    shadowDSVDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    CheckD3D(device->CreateDepthStencilView(shadowTex.Get(), &shadowDSVDesc, &shadowDSV));
    D3D11_SHADER_RESOURCE_VIEW_DESC shadowSRVDesc{};
    shadowSRVDesc.Format = DXGI_FORMAT_R32_FLOAT;
    shadowSRVDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    shadowSRVDesc.Texture2D.MipLevels = 1;
    CheckD3D(device->CreateShaderResourceView(shadowTex.Get(), &shadowSRVDesc, &shadowSRV));
    shadowStateDesc = {};
    shadowStateDesc.DepthEnable = true;
    shadowStateDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    shadowStateDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    CheckD3D(device->CreateDepthStencilState(&shadowStateDesc, &shadowState));
    auto shadowedScene = [&](ID3D11ShaderResourceView* caster, bool reverse = false)
    {
        params = beforeLighting;
        params.hostClipping = {};
        params.surface.x = .35f;
        params.model.m[0][0] = reverse ? -1.f : 1.f;
        context->PSSetShaderResources(12, 1, &nullView);
        context->OMSetRenderTargets(0, nullptr, shadowDSV.Get());
        context->ClearDepthStencilView(shadowDSV.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        context->OMSetDepthStencilState(shadowState.Get(), 0);
        context->PSSetShader(shadowPS.Get(), nullptr, 0);
        context->PSSetShaderResources(0, 1, &caster);
        UploadParameters();
        context->Draw(6, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->OMSetDepthStencilState(nullptr, 0);
        auto* map = shadowSRV.Get();
        context->PSSetShaderResources(12, 1, &map);
        params.model = Mat4::Identity();
        params.surface.x = -1;
        params.ambient = {.1f, .1f, .1f, 0};
        params.sunlight = {.6f, .6f, .6f, 0};
        params.lightDirection = {0, 0, -1, 0};
        params.shadow = {1, 1.f / 64, .0001f, 0};
        return DrawLitScene();
    };
    const auto unshadowed = shadowedScene(masked.srv.Get()), shadowed = shadowedScene(glass.srv.Get());
    Require(unshadowed[0] > 175 && shadowed[0] >= 24 && shadowed[0] <= 28,
            "Exterior shadow pass failed or removed ambient illumination");
    Require(shadowedScene(glass.srv.Get(), true)[0] < 30, "Reversed scenery stopped casting shadows");
    // Shadow edges must move continuously inside a texel, not jump by one ninth
    // of the direct light every time an integer Load crosses a pixel boundary.
    std::array<float, 64 * 64> edgeDepth;
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            edgeDepth[y * 64 + x] = x < 32 ? .5f : 1.f;
        }
    }
    auto edgeShadow = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, edgeDepth.data(), 64 * sizeof(float));
    auto* edgeView = edgeShadow.srv.Get();
    context->PSSetShaderResources(12, 1, &edgeView);
    params.shadowView.m[0][3] = -.015625f;
    const auto edgeStart = DrawLitScene();
    params.shadowView.m[0][3] += .005f;
    const auto edgeMoved = DrawLitScene();
    Require(int(edgeMoved[0]) - edgeStart[0] > 1 && int(edgeMoved[0]) - edgeStart[0] < 16,
            "Subtexel sun movement caused stepped building shadows");
    // A sloped receiver must not shadow itself over the comparison footprint.
    params.shadowView = Mat4::Identity();
    params.shadowView.m[2][0] = .064f;
    params.shadowView.m[2][3] = -.25f;
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            edgeDepth[y * 64 + x] = .5f + .064f * (2 * (x + .5f) / 64 - 1);
        }
    }
    auto slopeShadow = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, edgeDepth.data(), 64 * sizeof(float));
    auto* slopeView = slopeShadow.srv.Get();
    context->PSSetShaderResources(12, 1, &slopeView);
    Require(DrawLitScene()[0] > 175, "Sloped building receiver flickered from self-shadow acne");
    // At production screen footprints, derivatives of shadow UV can be tiny.
    // The old determinant cutoff disabled slope correction as the camera moved
    // across that threshold. Test the same receiver over a 10000x footprint range.
    std::vector<float> fineDepth(256 * 256);
    for (unsigned y = 0; y < 256; ++y)
    {
        for (unsigned x = 0; x < 256; ++x)
        {
            fineDepth[y * 256 + x] = .5f + 2 * ((x + .5f) / 256 - .5f);
        }
    }
    auto fineShadow = MakeTexture(DXGI_FORMAT_R32_FLOAT, 256, 256, fineDepth.data(), 256 * sizeof(float));
    auto* fineView = fineShadow.srv.Get();
    context->PSSetShaderResources(12, 1, &fineView);
    params.shadowView = Mat4::Identity();
    params.shadowView.m[0][0] = params.shadowView.m[1][1] = .0001f;
    params.shadowView.m[2][0] = .0001f;
    params.shadowView.m[2][3] = -.25f;
    params.shadow.y = 1.f / 256;
    for (float footprint : {.01f, .1f, 1.f, 10.f, 100.f})
    {
        params.model = Mat4::Identity();
        params.model.m[0][0] = params.model.m[1][1] = footprint;
        params.model.m[2][3] = .25f;
        params.view = Mat4::Identity();
        params.view.m[0][0] = params.view.m[1][1] = 1 / footprint;
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        UploadParameters();
        tex = glass.srv.Get();
        context->PSSetShaderResources(0, 1, &tex);
        context->Draw(6, 0);
        params.model = params.view = Mat4::Identity();
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
        Require(ReadPixel(32)[0] > 175, "Camera footprint switched off building shadow slope correction");
    }
    params.shadow.y = 1.f / 64;
    // Feed deliberately opposite old/new lighting. All intermediate frames must
    // interpolate visibility, including a distinct projection for the old map.
    params.shadowView = Mat4::Identity();
    params.previousShadowView = Mat4::Identity();
    params.previousShadowView.m[0][3] = 2; // old map projection lies outside its coverage -> lit
    auto* oldView = shadowSRV.Get();
    context->PSSetShaderResources(15, 1, &oldView);
    context->PSSetShaderResources(12, 1, &oldView);
    params.shadowTransition.x = 0;
    const auto oldShadow = DrawLitScene();
    params.shadowTransition.x = .25f;
    const auto quarterShadow = DrawLitScene();
    params.shadowTransition.x = .5f;
    const auto halfShadow = DrawLitScene();
    params.shadowTransition.x = .75f;
    const auto threeQuarterShadow = DrawLitScene();
    params.shadowTransition.x = 1;
    const auto newShadow = DrawLitScene();
    Require(oldShadow[0] > 175 && newShadow[0] < 30 && quarterShadow[0] > halfShadow[0] &&
                halfShadow[0] > threeQuarterShadow[0] && threeQuarterShadow[0] > newShadow[0],
            "Time simulation snapped shadow maps instead of blending each presented frame");
    // Moving the previous projection back into its coverage must restore shadow.
    params.previousShadowView = Mat4::Identity();
    params.shadowTransition.x = 0;
    Require(DrawLitScene()[0] < 30, "Previous shadow generation used the new map's transform");
}

void ShaderFixture::CheckMaterialsAndSky()
{
    params = beforeLighting;
    params.material.z = 2;
    params.ambient = {1, 1, 1, 0};
    params.sunlight = {};
    params.fog = {0, 4, 1, .8f};
    params.fogNear = params.fogColor = {0, 0, 1, 0};
    DrawScene(glass.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    auto midFog = ReadPixel(32);
    Require(midFog[0] > 135 && midFog[0] < 150,
            "Fog maximum was multiplied into the distance ramp instead of clamping it");
    params = beforeLighting;
    context->PSSetShaderResources(12, 1, &nullView);
    params.uvTransform = {1, 1, .5f, 0};
    DrawScene();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[1] > 200, "Material UV offset was ignored");
    params.uvTransform = {1, 1, 0, 0};
    DrawScene(masked.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 250, "Opaque exterior material-mask alpha removed geometry");
    params.surface.x = .35f;
    DrawScene(masked.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] < 3, "Material alpha test did not discard transparent texels");
    params.surface.y = 1;
    DrawScene(masked.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 250, "Material alpha comparison mode was ignored");
    params.surface = {-1, 4, 1, 0};
    params.uvTransform = {1, 1, 0, 0};
    params.fog = {0, .1f, 1, 1};
    params.fogColor = {0, 0, 1, 0};
    DrawScene();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[2] > 250 && ReadPixel(10)[0] < 5, "Weather distance fog ignored");
    params.fog = {10000, 50000, 1, 0};
    params.sunlight = {0, 0, 0, 0};
    params.precipitation = {0, 0, 1, 0};
    auto drawSky = [&]()
    {
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->IASetInputLayout(nullptr);
        context->VSSetShader(skyVS.Get(), nullptr, 0);
        context->PSSetShader(skyPS.Get(), nullptr, 0);
        UploadParameters();
        context->Draw(3, 0);
        context->IASetInputLayout(layout.Get());
        context->VSSetShader(vs.Get(), nullptr, 0);
        Composite(glass.srv.Get(), depthMatch.srv.Get());
    };
    params.upper = params.lower = params.skyMiddle = {.1f, .3f, .8f, 0};
    drawSky();
    Require(ReadPixel(10)[2] > 190, "Sky did not use exterior colors");
    params.upper = params.lower = params.skyMiddle = {.15f, .15f, .15f, 0};
    drawSky();
    auto storm = ReadPixel(10);
    Require(std::abs(int(storm[0]) - storm[2]) < 2 && storm[2] < 60, "Overcast sky remained fixed blue");
    params.upper = params.lower = params.skyMiddle = {.001f, .001f, .002f, 0};
    drawSky();
    Require(ReadPixel(10)[2] < 3, "Night sky retained daylight brightness");
    const auto beforeSolar = params;
    params.upper = params.lower = params.skyMiddle = {};
    params.sunDisk = {10, 10, 10, 0};
    params.sunDirection = {0, 0, 1, 0};
    drawSky();
    Require(ReadPixel(32)[0] > 200, "Daytime solar disc was not visible");
    params.camera.z = 1;
    params.inverseView.m[2][2] = -1;
    params.sunDirection = {0, 0, -1, 0};
    drawSky();
    Require(ReadPixel(32)[0] < 3, "Solar disc remained visible below the horizon");
    params = beforeSolar;
    params.clouds[0] = {1, 0, 0, 1};
    params.cloudColors[0] = {1, 0, 0, 0};
    auto* cloud = glass.srv.Get();
    context->PSSetShaderResources(8, 1, &cloud);
    drawSky();
    Require(ReadPixel(10)[0] > 250 && ReadPixel(10)[2] < 5, "Weather cloud texture/color was not drawn");
}

void ShaderFixture::CheckEffectsAndTerrain()
{
    // Fire effects must show palette-colored emission even with no ambient light.
    const auto beforeEffects = params;
    params = beforeLighting;
    params.hostClipping = {};
    params.ambient = {};
    params.sunlight = {};
    params.effect = {1, 1, 0, 1};
    params.tint = {.5f, .5f, .5f, 1};
    const unsigned warm[]{0xff0040ff, 0xff00c0ff};
    auto palette = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, warm, 8);
    auto* paletteView = palette.srv.Get();
    context->PSSetShaderResources(13, 1, &paletteView);
    DrawScene();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 250 && ReadPixel(10)[1] < 80 && ReadPixel(10)[2] < 5,
            "Fire intensity was not mapped to its authored warm palette");
    Require(ReadPixel(54)[0] > 250 && ReadPixel(54)[1] > 175, "Flame palette lost distinct intensity levels");
    const auto flameParams = params;
    ApplyEffectCurves({EffectCurve{6, 0, 0, 1, 0, 1, {0, 1}}}, .5, params);
    DrawScene();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[1] > 175, "Authored fire animation left the captured texture frozen");
    params = flameParams;
    // Reproduce an un-oriented XY fire card lying flat in Skyrim's Z-up world.
    // Replay the authored billboard and child transform through production VS/PS.
    auto flameNode = Mat4::Identity();
    flameNode.m[1][1] = flameNode.m[2][2] = 0;
    flameNode.m[1][2] = -1;
    flameNode.m[2][1] = 1;
    auto flameChild = Mat4::Identity();
    flameChild.m[2][3] = -.5f;
    const std::array flameSteps{BillboardStep{flameNode, 3}, BillboardStep{flameChild}};
    params.view = Mat4::Identity();
    params.view.m[1][1] = params.view.m[2][2] = 0;
    params.view.m[1][2] = 1;
    params.view.m[2][1] = .1f;
    params.view.m[2][3] = .75f;
    params.camera = {0, -10, 0, 0};
    params.hostClipping = {};
    auto renderFlameCard = [&](const Mat4& model, ID3D11ShaderResourceView* texture = nullptr)
    {
        params.model = model;
        target = output.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        const float clear[4]{};
        context->ClearRenderTargetView(target, clear);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        auto* source = texture ? texture : diffuse.srv.Get();
        context->PSSetShaderResources(0, 1, &source);
        UploadParameters();
        context->Draw(6, 0);
    };
    renderFlameCard(flameChild);
    Require(ReadPixel(10, 16)[0] < 5, "Flat captured flame failure was not reproduced");
    renderFlameCard(BillboardModel(flameSteps, Mat4::Identity(), {0, -10, 0}));
    Require(ReadPixel(10, 16)[0] > 250 && ReadPixel(10, 48)[0] > 250,
            "Retained flame card stayed horizontal instead of using its authored billboard axis");
    // A vertically asymmetric card detects roll: the old normal-only shortest
    // turn faced a raised rear eye correctly while displaying the card upside down.
    const unsigned uprightColors[]{0xff0000ff, 0xff00ff00};
    auto uprightTexture = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 2, uprightColors, 4);
    Vec3 rearNormal{0, 100, 10};
    BillboardUnit(rearNormal);
    params.camera = {0, 100, 10, 0};
    params.effect = {1, 0, 0, 1};
    params.tint = {1, 1, 1, 1};
    params.view.m[0][0] = -1;
    params.view.m[1][1] = -rearNormal.z;
    params.view.m[1][2] = rearNormal.y;
    params.view.m[2][1] = -.1f * rearNormal.y;
    params.view.m[2][2] = -.1f * rearNormal.z;
    auto oldRearPose = Mat4::Identity();
    oldRearPose.m[1][1] = -rearNormal.z;
    oldRearPose.m[2][1] = -rearNormal.y;
    oldRearPose.m[1][2] = rearNormal.y;
    oldRearPose.m[2][2] = rearNormal.z;
    renderFlameCard(oldRearPose * flameChild, uprightTexture.srv.Get());
    Require(ReadPixel(32, 16)[1] > 250 && ReadPixel(32, 48)[0] > 250,
            "Rear-view flame roll failure was not reproduced");
    renderFlameCard(BillboardModel(flameSteps, Mat4::Identity(), {0, 100, 10}), uprightTexture.srv.Get());
    Require(ReadPixel(32, 16)[0] > 250 && ReadPixel(32, 48)[1] > 250,
            "Camera-facing flame rolled upside down from a raised rear view");
    params = flameParams;
    // Test fractional opacity and transparent holes against retained scenery.
    params = beforeLighting;
    params.hostClipping = {};
    const unsigned halfWhite = 0x80ffffff;
    auto translucent = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &halfWhite, 4);
    auto overlay = [&](ID3D11ShaderResourceView* sprite)
    {
        DrawScene();
        context->OMSetBlendState(blend.Get(), nullptr, ~0u);
        params.model.m[2][3] = .125f;
        UploadParameters();
        context->PSSetShaderResources(0, 1, &sprite);
        context->Draw(6, 0);
        params.model = Mat4::Identity();
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
    };
    overlay(translucent.srv.Get());
    Require(ReadPixel(10)[0] > 250 && ReadPixel(10)[1] > 180 && ReadPixel(10)[1] < 195,
            "Transparent scenery was rendered as an opaque surface");
    overlay(masked.srv.Get());
    Require(ReadPixel(10)[0] > 250 && ReadPixel(10)[1] < 5 && ReadPixel(54)[1] > 250,
            "Zero-alpha effect texels hid nearby scenery");
    // Available landscape noise must modulate the retained LOD color.
    params = beforeLighting;
    params.hostClipping = {};
    params.detail.z = 1;
    auto* noiseView = glass.srv.Get();
    context->PSSetShaderResources(14, 1, &noiseView);
    DrawScene(glass.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    const auto brightNoise = ReadPixel(32);
    noiseView = lead.srv.Get();
    context->PSSetShaderResources(14, 1, &noiseView);
    DrawScene(glass.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(brightNoise[0] > ReadPixel(32)[0] + 15, "Loaded landscape noise detail was ignored");
    // Terrain normals are model-space data with Y/Z channel order, not tangent normals.
    params = beforeLighting;
    params.hostClipping = {};
    params.ambient = {};
    params.sunlight = {1, 1, 1, 0};
    params.lightDirection = {0, 0, -1, 0};
    params.material.x = 1;
    params.detail = {1, 1, 0, 0};
    const unsigned terrainNormal = 0xff80ff80;
    auto normalTex = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &terrainNormal, 4);
    auto* terrainNormalView = normalTex.srv.Get();
    context->PSSetShaderResources(4, 1, &terrainNormalView);
    DrawScene(glass.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    const auto terrainLit = ReadPixel(32);
    params.detail.y = 0;
    DrawScene(glass.srv.Get());
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(terrainLit[0] > 245 && ReadPixel(32)[0] < 5, "Terrain model-space normal channel order was lost");
    context->PSSetShaderResources(4, 1, &nullView);
    params = beforeEffects;
}

// Verify particle placement, appearance, clipping, and motion through the window.
void ShaderFixture::CheckWeatherSprites()
{
    // Render weather through its production instanced stages with actual sprite
    // masks and authored sizes. The foreground uses the private reversed depth.
    D3D11_TEXTURE2D_DESC weatherDepthDesc{};
    weatherDepthDesc.Width = weatherDepthDesc.Height = 64;
    weatherDepthDesc.MipLevels = weatherDepthDesc.ArraySize = weatherDepthDesc.SampleDesc.Count = 1;
    weatherDepthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    weatherDepthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> weatherDepth;
    ComPtr<ID3D11DepthStencilView> weatherDSV;
    CheckD3D(device->CreateTexture2D(&weatherDepthDesc, nullptr, &weatherDepth));
    CheckD3D(device->CreateDepthStencilView(weatherDepth.Get(), nullptr, &weatherDSV));
    D3D11_DEPTH_STENCIL_DESC weatherState{};
    weatherState.DepthEnable = true;
    weatherState.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    weatherState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D11DepthStencilState> weatherRead;
    CheckD3D(device->CreateDepthStencilState(&weatherState, &weatherRead));
    const Float4 opening{0, 0, 1, -.5f}, closedAperture{};
    auto weatherOpening = MakeTexture(DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, &opening, sizeof(opening));
    auto closedWeatherOpening =
        MakeTexture(DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, &closedAperture, sizeof(closedAperture));
    auto zeroGameDepth = MakeTexture(DXGI_FORMAT_R32_FLOAT, 1, 1, &front, 4);
    const unsigned weatherRed = 0xff0000ff;
    auto weatherSprite = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &weatherRed, 4);
    params = Params{};
    params.viewport = {1.f / 64, 1.f / 64, 0, 1};
    params.camera = {};
    params.settings.x = 1;
    params.ambient = {1, 1, 1, 0};
    params.fog.w = 0;
    params.view = stableLens;
    params.view.m[2][2] = 1;
    params.view.m[2][3] = -.1f;
    Require(Inverse(params.view, params.inverseView), "Weather fixture camera was singular");
    params.exteriorDepth = {.1f, 1};
    params.quality.z = 1;
    params.particleShape = {.15f, .15f, 1, 1};
    params.particleAtlas = {1, 1, 0, 0};
    params.particleVolume = {16, 0, 0, 7};
    auto weatherFrame =
        [&](ID3D11ShaderResourceView* sprite, ID3D11ShaderResourceView* entry, float foreground = 0)
    {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* empty = nullptr;
        context->PSSetShaderResources(6, 1, &empty);
        context->ClearDepthStencilView(weatherDSV.Get(), D3D11_CLEAR_DEPTH, foreground, 0);
        auto* target = output.rtv.Get();
        context->OMSetRenderTargets(1, &target, weatherDSV.Get());
        const float clear[]{0, 0, 0, 1};
        context->ClearRenderTargetView(target, clear);
        context->OMSetBlendState(blend.Get(), nullptr, ~0u);
        context->OMSetDepthStencilState(weatherRead.Get(), 0);
        context->RSSetState(raster.Get());
        context->RSSetViewports(1, &viewport);
        context->IASetInputLayout(nullptr);
        context->VSSetShader(particleVS.Get(), nullptr, 0);
        context->PSSetShader(particlePS.Get(), nullptr, 0);
        auto* game = zeroGameDepth.srv.Get();
        context->PSSetShaderResources(0, 1, &sprite);
        context->PSSetShaderResources(2, 1, &game);
        context->PSSetShaderResources(7, 1, &entry);
        UploadParameters();
        context->DrawInstanced(6, 256, 0, 0);
        return ReadImage();
    };
    auto coloredPixels = [](const auto& frame)
    {
        unsigned count = 0;
        for (size_t i = 0; i < frame.size(); i += 4)
        {
            count += frame[i] > 10;
        }
        return count;
    };
    const auto flakes = weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get());
    Require(coloredPixels(flakes) > 5, "Weather-record sprite particles were invisible");
    params.exteriorClipPlane = WindowExteriorClipPlane(Mat4::Identity(), {0, 0, 8}, {0, 0, -1}, 1);
    Require(coloredPixels(weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get())) == 0,
            "Weather particles on the room side of the facade were visible");
    params.exteriorClipPlane = {};
    params.particleCenter.z = 16;
    Require(coloredPixels(weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get())) <
                coloredPixels(flakes),
            "Distant snow retained a large screen-space size");
    params.particleCenter = {};
    params.particleAtlas.x = 2;
    const auto atlasFlakes = weatherFrame(diffuse.srv.Get(), weatherOpening.srv.Get());
    unsigned greenFlakes = 0;
    for (size_t i = 0; i < atlasFlakes.size(); i += 4)
    {
        greenFlakes += atlasFlakes[i + 1] > 10;
    }
    Require(coloredPixels(atlasFlakes) > 0 && greenFlakes > 0,
            "Weather sprite atlas variants were not selected");
    params.particleAtlas.x = 1;
    for (size_t i = 0; i < flakes.size(); i += 4)
    {
        Require(flakes[i + 1] == 0 && flakes[i + 2] == 0, "Weather sprites lost source texture color");
    }
    Require(coloredPixels(weatherFrame(masked.srv.Get(), weatherOpening.srv.Get())) == 0,
            "Transparent snow sprite holes became white balls");
    Require(coloredPixels(weatherFrame(weatherSprite.srv.Get(), closedWeatherOpening.srv.Get())) == 0,
            "Weather was drawn outside the glass aperture");
    Require(coloredPixels(weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get(), 1)) == 0,
            "Snow ignored foreground exterior depth");
    params.particleMotion = {1, 0, -1, .5f};
    Require(weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get()) != flakes,
            "Wind/fall/rotation left snow frozen");
    params.particleMotion = {};
    params.particleShape.x = params.particleShape.y = .03f;
    Require(coloredPixels(weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get())) <
                coloredPixels(flakes),
            "Weather ignored authored particle size");
    params.particleShape = {.15f, .15f, 0, 1};
    Require(coloredPixels(weatherFrame(weatherSprite.srv.Get(), weatherOpening.srv.Get())) == 0,
            "Inactive weather still emitted snow");
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->IASetInputLayout(layout.Get());
    context->VSSetShader(vs.Get(), nullptr, 0);
    params = beforeLighting;
    UploadParameters();
}

void ShaderFixture::CheckHostContext()
{
    ComPtr<ID3D11Device1> dev1;
    ComPtr<ID3D11DeviceContext1> ctx1;
    CheckD3D(device.As(&dev1));
    CheckD3D(context.As(&ctx1));
    ComPtr<ID3DDeviceContextState> isolated, previous;
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0};
    CheckD3D(dev1->CreateDeviceContextState(0, levels, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                            &isolated));
    context->PSSetShader(glassPS.Get(), nullptr, 0);
    ctx1->SwapDeviceContextState(isolated.Get(), &previous);
    context->ClearState();
    ctx1->SwapDeviceContextState(previous.Get(), nullptr);
    ComPtr<ID3D11PixelShader> restored;
    context->PSGetShader(&restored, nullptr, nullptr);
    Require(restored.Get() == glassPS.Get(), "Host pipeline state was not restored");
}
} // namespace shader_test
