// Exercise the production shaders with window, shell, and exterior geometry.
#include "ShaderFixture.h"
#include "rendering/RoomDepth.h"
namespace shader_test
{
namespace
{
// Emulate a renderer that substitutes a conventional room-depth SRV when a reader binds it.
struct RoomDepthProvider
{
    ID3D11DeviceContext& context;
    ID3D11ShaderResourceView* nativeDepth;
    ID3D11ShaderResourceView* conventionalDepth{};

    // Substitute the active view and pass through unrelated shader resources.
    void PSSetShaderResources(UINT slot, UINT count, ID3D11ShaderResourceView* const* resources)
    {
        if (count == 1 && resources[0] == nativeDepth && conventionalDepth)
        {
            context.PSSetShaderResources(slot, 1, &conventionalDepth);
        }
        else
        {
            context.PSSetShaderResources(slot, count, resources);
        }
    }

    // Expose the resource the shader actually receives.
    void PSGetShaderResources(UINT slot, UINT count, ID3D11ShaderResourceView** resources)
    {
        context.PSGetShaderResources(slot, count, resources);
    }

    // Query the actual output targets for the room-depth hazard check.
    void OMGetRenderTargets(UINT count, ID3D11RenderTargetView** targets, ID3D11DepthStencilView** depth)
    {
        context.OMGetRenderTargets(count, targets, depth);
    }

    // Forward output attachment changes, including the request to retain UAVs.
    void OMSetRenderTargetsAndUnorderedAccessViews(
        UINT count, ID3D11RenderTargetView* const* targets, ID3D11DepthStencilView* depth, UINT uavSlot,
        UINT uavCount, ID3D11UnorderedAccessView* const* uavs, const UINT* counters)
    {
        context.OMSetRenderTargetsAndUnorderedAccessViews(count, targets, depth, uavSlot, uavCount, uavs,
                                                         counters);
    }
};
} // namespace

// Keep windows visible and foreground objects opaque across changes in the room-depth provider.
void ShaderFixture::CheckRoomDepthCompatibility()
{
    const auto saved = params;
    D3D11_TEXTURE2D_DESC description{};
    description.Width = description.Height = 64;
    description.ArraySize = description.MipLevels = description.SampleDesc.Count = 1;
    description.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
    description.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> room;
    CheckD3D(device->CreateTexture2D(&description, nullptr, &room));
    D3D11_DEPTH_STENCIL_VIEW_DESC outputDescription{};
    outputDescription.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    outputDescription.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11DepthStencilView> roomOutput;
    CheckD3D(device->CreateDepthStencilView(room.Get(), &outputDescription, &roomOutput));
    D3D11_SHADER_RESOURCE_VIEW_DESC inputDescription{};
    inputDescription.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    inputDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    inputDescription.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> roomInput;
    CheckD3D(device->CreateShaderResourceView(room.Get(), &inputDescription, &roomInput));

    constexpr float paneDepth = .625f;
    std::array<float, 64 * 64> visibleDepth;
    for (unsigned row = 0; row < 64; ++row)
    {
        std::fill_n(visibleDepth.begin() + row * 64, 32, paneDepth);
        std::fill_n(visibleDepth.begin() + row * 64 + 32, 32, .25f);
    }
    auto conventional = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, visibleDepth.data(), 64 * sizeof(float));
    RoomDepthProvider provider{*context.Get(), roomInput.Get()};
    auto otherExterior = MakeTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, 64, 64, nullptr, 0, true);
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, otherExterior);
    params.view = Mat4::Identity();
    params.inverseView = Mat4::Identity();
    params.model = Mat4::Identity();
    params.model.m[2][3] = paneDepth - .5f;
    params.material.z = 2;
    params.quality.x = 3;
    UploadParameters();
    const float exteriorColor[]{1, 0, 0, 1};
    context->ClearRenderTargetView(exterior.rtv.Get(), exteriorColor);
    // Resolve each frame's room view, then draw the production glass shader with it.
    const auto render = [&](float rawDepth, ID3D11ShaderResourceView* substitute, bool nativeReversed = false)
    {
        auto* color = output.rtv.Get();
        auto* prior = depthFront.srv.Get();
        context->PSSetShaderResources(2, 1, &prior);
        context->OMSetRenderTargets(1, &color, roomOutput.Get());
        context->ClearDepthStencilView(roomOutput.Get(), D3D11_CLEAR_DEPTH, rawDepth, 0);
        provider.conventionalDepth = substitute;
        const auto depth = ResolveRoomDepth(provider, *roomInput.Get(), nativeReversed);
        ComPtr<ID3D11ShaderResourceView> restoredInput;
        ComPtr<ID3D11DepthStencilView> restoredDepth;
        ComPtr<ID3D11RenderTargetView> restoredColor;
        context->PSGetShaderResources(2, 1, &restoredInput);
        context->OMGetRenderTargets(1, &restoredColor, &restoredDepth);
        Require(depth.Get() == (substitute && !nativeReversed ? substitute : roomInput.Get()),
                "room depth did not follow the camera and binding");
        Require(restoredInput.Get() == prior && restoredDepth == roomOutput && restoredColor.Get() == color,
                "resolving room depth changed the host bindings");
        Composite(glass.srv.Get(), depth.Get());
    };

    render(paneDepth, nullptr);
    Require(ReadPixel(18)[0] > 100 && ReadPixel(46)[0] > 100, "conventional float depth hid the pane");
    render(1 - paneDepth, nullptr);
    Require(ReadPixel(18)[2] > 245, "raw reversed depth did not reproduce the occlusion failure");
    render(1 - paneDepth, conventional.srv.Get());
    Require(ReadPixel(18)[0] > 100 && ReadPixel(46)[2] > 245, "resolved depth lost the pane or foreground occlusion");
    render(paneDepth, nullptr);
    Require(ReadPixel(46)[0] > 100, "disabling the provider left a stale substituted depth view");

    // Render a perspective pane against raw reversed depth on the same float-with-stencil resource.
    constexpr float nearPlane = .5f, farPlane = 32.f, distance = 4.f;
    auto projection = Mat4::Identity();
    projection.m[3][2] = 1;
    params.view = CameraRelativePerspective(projection, nearPlane, farPlane, true);
    Require(Inverse(params.view, params.inverseView), "reversed glass projection is singular");
    params.model.m[0][0] = params.model.m[1][1] = distance;
    params.model.m[2][3] = distance - .5f;
    UploadParameters();
    constexpr float rawPaneDepth = nearPlane * (farPlane / distance - 1.f) / (farPlane - nearPlane);
    render(rawPaneDepth, conventional.srv.Get(), true);
    Require(ReadPixel(18)[0] > 100 && ReadPixel(46)[0] > 100,
            "native reversed room depth hid the matching pane");
    render(rawPaneDepth * 2, nullptr, true);
    Require(ReadPixel(18)[2] > 245 && ReadPixel(46)[2] > 245,
            "native reversed room depth lost foreground occlusion");
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, otherExterior);
    params = saved;
    UploadParameters();
}

// Compare the landmarks visible from individually mapped openings.
void ShaderFixture::CheckIndividualWindowViews()
{
    const auto saved = params;
    params = beforeLighting;
    params.hostClipping = {};
    params.material.z = 2;
    params.reflection.w = 0;
    params.camera = {0, -100, 100, 0};
    params.exteriorDepth = {.1f, 0, 1};
    params.view = {};
    params.view.m[0][0] = .01f;
    params.view.m[1][2] = .01f;
    params.view.m[1][3] = -1;
    params.view.m[2][1] = .0025f;
    params.view.m[2][3] = .5f;
    params.view.m[3][3] = 1;
    const auto roomProjection = params.view;
    // Two room windows are much closer together and at different setbacks
    // than the outdoor ones. A common door transform misses both landmarks.
    std::vector<WindowSurface> inside{{{-60, 0, 100}, {0, -1, 0}, 60, 160},
                                      {{60, 0, 100}, {0, -1, 0}, 60, 160}};
    std::vector<WindowSurface> outside{{{-300, 500, 100}, {0, 1, 0}, 60, 160},
                                       {{300, 700, 100}, {0, 1, 0}, 60, 160}};
    const unsigned redPixel = 0xff0000ff, greenPixel = 0xff00ff00;
    auto red = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &redPixel, 4);
    auto green = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &greenPixel, 4);
    std::vector<ID3D11ShaderResourceView*> colors{red.srv.Get(), green.srv.Get()};
    std::vector<Mat4> portals;
    const auto independent = AlignWindows(inside, outside, Mat4::Identity());
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Require(independent[i].matched && independent[i].exterior == static_cast<int>(i),
                "different facade setbacks did not select their actual exterior openings");
        portals.push_back(independent[i].portal);
    }
    float landmarkWidth = 70;
    const auto plane = [](Vec3 center, float width, float height)
    {
        auto model = Mat4::Identity();
        model.m[0][0] = width * .5f;
        model.m[0][3] = center.x;
        model.m[1][1] = model.m[1][2] = 0;
        model.m[1][3] = center.y;
        model.m[2][1] = height * .5f;
        model.m[2][2] = 0;
        model.m[2][3] = center.z;
        return model;
    };
    const auto render = [&](bool align, ID3D11ShaderResourceView* depth)
    {
        context->ClearRenderTargetView(output.rtv.Get(), blue);
        for (size_t window = 0; window < inside.size(); ++window)
        {
            context->PSSetShaderResources(1, 1, &nullView);
            auto* target = exterior.rtv.Get();
            context->OMSetRenderTargets(1, &target, nullptr);
            context->ClearRenderTargetView(target, blue);
            context->OMSetBlendState(nullptr, nullptr, ~0u);
            context->PSSetShader(scenePS.Get(), nullptr, 0);
            params.view.m[2][3] = -.0025f * params.camera.y;
            const auto& pane = inside[window];
            const auto portal = align ? portals[window] : Mat4::Identity();
            params.exteriorClipPlane = align ? WindowExteriorClipPlane(portal, pane.center, pane.normal, 4.f)
                                             : std::array<float, 4>{};
            params.exteriorDepth.y = 1;
            params.quality.z = 1 / std::sqrt(Distance2(TransformDirection(portal, {1, 0, 0}), {}));
            for (size_t landmark = 0; landmark < outside.size(); ++landmark)
            {
                params.model = portal * plane(outside[landmark].center + Vec3{0, 100, 0}, landmarkWidth, 180);
                UploadParameters();
                context->PSSetShaderResources(0, 1, &colors[landmark]);
                context->Draw(6, 0);
                // An opaque captured glass layer sits exactly at the matched
                // outdoor opening; it must not cover the farther landmark.
                params.model = portal * plane(outside[landmark].center, landmarkWidth, 180);
                UploadParameters();
                auto* opaqueGlass = wood.srv.Get();
                context->PSSetShaderResources(0, 1, &opaqueGlass);
                context->Draw(6, 0);
            }
            params.view = roomProjection;
            params.model = plane(pane.center, pane.width, pane.height);
            params.exteriorDepth.y = 0;
            UploadParameters();
            Composite(glass.srv.Get(), depth, true);
        }
        return ReadImage();
    };
    render(false, depthMatch.srv.Get());
    Require(ReadPixel(13)[2] > 240 && ReadPixel(51)[2] > 240, "door-layout mismatch was not reproduced");
    render(true, depthMatch.srv.Get());
    Require(ReadPixel(13)[0] > 180 && ReadPixel(13)[1] < 10 && ReadPixel(51)[1] > 180 &&
                ReadPixel(51)[0] < 10,
            "independent windows lost their distinct outdoor landmarks or overwrote each other's composite");
    Require(ReadPixel(32)[2] > 240, "independent window views overwrote the room between openings");
    render(true, depthFront.srv.Get());
    Require(ReadPixel(13)[2] > 240 && ReadPixel(51)[2] > 240,
            "room objects stopped occluding mapped windows");
    // Only the first window has an outdoor counterpart. All four must view
    // different landmarks in one continuous exterior coordinate system.
    inside.clear();
    outside.clear();
    portals.clear();
    for (float x : {-75.f, -25.f, 25.f, 75.f})
    {
        inside.push_back({{x, 0, 100}, {0, -1, 0}, 30, 160});
        outside.push_back({{x + 10, 20, 100}, {0, 1, 0}, 30, 160});
    }
    const auto shared = AlignWindows(inside, std::span(outside).first(1), Mat4::Identity());
    for (const auto& placement : shared)
    {
        Require(placement.valid, "four-window shader fixture lost a facade view");
        portals.push_back(placement.portal);
    }
    const unsigned pinkPixel = 0xffff00ff, yellowPixel = 0xff00ffff;
    auto pink = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &pinkPixel, 4);
    auto yellow = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &yellowPixel, 4);
    colors = {red.srv.Get(), green.srv.Get(), pink.srv.Get(), yellow.srv.Get()};
    landmarkWidth = 38;
    render(true, depthMatch.srv.Get());
    const auto first = ReadPixel(8), second = ReadPixel(24), third = ReadPixel(40), fourth = ReadPixel(56);
    Require(first[0] > 180 && first[1] < 10 && second[1] > 180 && second[0] < 10 && third[0] > 180 &&
                third[2] > 180 && third[1] < 10 && fourth[0] > 180 && fourth[1] > 180 && fourth[2] < 10,
            "shared-anchor windows repeated one view or lost their relative exterior sightlines");
    render(true, depthFront.srv.Get());
    Require(ReadPixel(8)[2] > 240 && ReadPixel(56)[2] > 240,
            "shared-anchor window views ignored foreground room depth");
    // Four recessed windows span more room width than the building facade.
    // Fit their exterior positions and verify distinct landmarks still render
    // through the exterior view and depth-tested glass shaders.
    std::array<float, 64> facadeDepth{};
    for (size_t i = 0; i < inside.size(); ++i)
    {
        inside[i].center.y = 10.f * i;
        for (size_t x = i * 16; x < (i + 1) * 16; ++x)
        {
            facadeDepth[x] = .5f + .0025f * inside[i].center.y;
        }
    }
    const auto host = MakeHostVolume(Mat4::Identity(), {-80, -200, 0}, {50, 20, 300}, 0);
    const auto fitted = AlignWindows(inside, std::span(outside).first(1), Mat4::Identity(), host);
    portals.clear();
    for (size_t i = 0; i < fitted.size(); ++i)
    {
        Mat4 inverse{};
        Require(fitted[i].valid && Inverse(fitted[i].portal, inverse), "fitted shader window has no portal");
        portals.push_back(fitted[i].portal);
        outside[i].center = Transform(inverse, inside[i].center);
    }
    auto fittedDepth = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 1, facadeDepth.data(), 64 * sizeof(float));
    landmarkWidth = 25;
    render(true, fittedDepth.srv.Get());
    const auto fittedFirst = ReadPixel(8), fittedSecond = ReadPixel(24), fittedThird = ReadPixel(40),
               fittedFourth = ReadPixel(56);
    Require(fittedFirst[0] > 180 && fittedFirst[1] < 10 && fittedSecond[1] > 180 && fittedSecond[0] < 10 &&
                fittedThird[0] > 180 && fittedThird[2] > 180 && fittedThird[1] < 10 &&
                fittedFourth[0] > 180 && fittedFourth[1] > 180 && fittedFourth[2] < 10,
            "facade fitting lost distinct scenery through recessed, compressed window placements");
    render(true, depthFront.srv.Get());
    Require(ReadPixel(8)[2] > 240 && ReadPixel(56)[2] > 240,
            "fitted facade views ignored foreground occlusion");
    outside.clear();
    for (size_t i = 0; i < inside.size(); ++i)
    {
        inside[i].center.y = 0;
        outside.push_back({{-240 + 160.f * i, 500, 100}, {0, 1, 0}, 60, 320});
    }
    const auto scaled = AlignWindows(inside, outside, Mat4::Identity());
    portals.clear();
    for (size_t i = 0; i < scaled.size(); ++i)
    {
        Require(scaled[i].matched && scaled[i].exterior == static_cast<int>(i) &&
                    std::abs(scaled[i].portal.m[2][2] - .5f) < .001f,
                "scaled facade row did not pair its exterior apertures");
        portals.push_back(scaled[i].portal);
    }
    landmarkWidth = 70;
    render(true, depthMatch.srv.Get());
    const auto scaledFirst = ReadPixel(8), scaledSecond = ReadPixel(24), scaledThird = ReadPixel(40),
               scaledFourth = ReadPixel(56);
    Require(scaledFirst[0] > 180 && scaledFirst[1] < 10 && scaledSecond[1] > 180 && scaledSecond[0] < 10 &&
                scaledThird[0] > 180 && scaledThird[2] > 180 && scaledThird[1] < 10 &&
                scaledFourth[0] > 180 && scaledFourth[1] > 180 && scaledFourth[2] < 10,
            "different building and aperture scales lost the four corresponding exterior landmarks");
    params = saved;
    UploadParameters();
}
// Check that host bounds clip identified LOD proxies while preserving scenery.
void ShaderFixture::CheckHostClipping()
{
    // Scenery behind the pane (depth .75) must survive a nearer, opaque wooden
    // surface (depth .25) that lies on the room side of the aperture (depth .5).
    params.model.m[2][3] = .25f;
    UploadParameters();
    tex = diffuse.srv.Get();
    context->PSSetShaderResources(0, 1, &tex);
    context->Draw(6, 0);
    params.model.m[2][3] = -.25f;
    UploadParameters();
    tex = wood.srv.Get();
    context->PSSetShaderResources(0, 1, &tex);
    context->Draw(6, 0);
    // An identified LOD facade lies behind the pane and before the scenery.
    // It opts into proxy clipping even though this fixture samples plain wood.
    params.model.m[2][3] = .125f;
    UploadParameters();
    context->Draw(6, 0);
    // The inn-like case covers only the lower half of the aperture.
    params.model.m[1][1] = .5f;
    params.model.m[1][3] = -.5f;
    UploadParameters();
    context->Draw(6, 0);
    params.model = Mat4::Identity();
    UploadParameters();
    const float blue[]{0, 0, 1, 1};
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    auto left = ReadPixel(10), right = ReadPixel(54);
    Require(
        left[0] > 150 && left[1] < 10 && right[1] > 150 && right[0] < 10,
        "A wooden surface before the aperture blocked the outdoor scenery, or distinct sightlines were lost");
    Require(ReadPixel(10, 48)[0] > 150 && ReadPixel(54, 48)[1] > 150,
            "A wooden panel still obstructed the lower half of the aperture");
    // A proxy mesh crosses the host boundary. Preserve its outside fragments.
    params.hostVolume = MakeHostVolume(Mat4::Identity(), {-2, -2, .55f}, {0, 2, .7f}, 0).worldToBox;
    params.model.m[2][3] = .125f;
    UploadParameters();
    context->PSSetShaderResources(1, 1, &nullView);
    target = exterior.rtv.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(nullptr, nullptr, ~0u);
    context->PSSetShader(scenePS.Get(), nullptr, 0);
    tex = wood.srv.Get();
    context->PSSetShaderResources(0, 1, &tex);
    context->Draw(6, 0);
    params.model = Mat4::Identity();
    UploadParameters();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(
        ReadPixel(10)[0] > 150 && ReadPixel(10)[1] < 10 && ReadPixel(54)[0] > 100 && ReadPixel(54)[1] > 40 &&
            ReadPixel(54)[1] < 100,
        "Spatial clipping removed exterior fragments of a shared mesh or retained its interior obstruction");
    // Detailed geometry next to the door must survive at every height and slope,
    // including the building's own facade, railings, roof, and small textures.
    // Only an identified object-LOD proxy at the same location may disappear.
    auto hostSurface = [&](const Mat4& model, bool proxy, bool validVolume = true, bool landscape = false)
    {
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, blue);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        params.hostVolume = MakeHostVolume(Mat4::Identity(), {-2, -2, .3f}, {2, 2, .8f}, 0).worldToBox;
        const bool objectLOD = IsObjectLODProxy(
            false, landscape, proxy ? "textures/lod/atlas.dds" : "textures/architecture/wood.dds");
        params.hostClipping = {ClipHostProxy(objectLOD, validVolume) ? 1.f : 0.f, 0, 0, 0};
        params.model = model;
        Mat4 inverse{};
        Require(Inverse(model, inverse), "Invalid host surface fixture");
        auto projection = Mat4::Identity();
        projection.m[2][3] = .125f;
        params.view = projection * inverse;
        UploadParameters();
        tex = wood.srv.Get();
        context->PSSetShaderResources(0, 1, &tex);
        context->Draw(6, 0);
        params.model = params.view = Mat4::Identity();
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
        return ReadPixel(32);
    };
    auto floor = Mat4::Identity();
    floor.m[2][3] = .125f;
    auto pixel = hostSurface(floor, false);
    Require(pixel[0] > 100 && pixel[1] > 40 && pixel[2] < 60,
            "Host-owned doorway floor was removed with the facade");
    pixel = hostSurface(floor, true);
    Require(pixel[2] > 250 && pixel[0] < 5, "A low-detail proxy at the floor location was not clipped");
    pixel = hostSurface(floor, true, true, true);
    Require(pixel[0] > 100 && pixel[2] < 60, "Landscape LOD was erased with an object proxy");
    auto wall = Mat4::Identity();
    wall.m[1][1] = wall.m[2][2] = 0;
    wall.m[1][2] = -1;
    wall.m[2][1] = .1f;
    wall.m[2][3] = .5f;
    pixel = hostSurface(wall, false);
    Require(pixel[0] > 100 && pixel[2] < 60, "Detailed wall, door, or railing near the entrance was clipped");
    pixel = hostSurface(wall, true);
    Require(pixel[2] > 250 && pixel[0] < 5, "An identified low-detail facade still obstructed the window");
    auto ramp = floor;
    ramp.m[2][1] = .1f;
    pixel = hostSurface(ramp, false);
    Require(pixel[0] > 100 && pixel[2] < 60, "A gentle entrance ramp was clipped");
    auto roof = floor;
    roof.m[2][3] = .25f;
    pixel = hostSurface(roof, false);
    Require(pixel[0] > 100 && pixel[2] < 60, "Detailed geometry above the doorway was clipped");
    auto outside = roof;
    outside.m[0][3] = 5;
    pixel = hostSurface(outside, true);
    Require(pixel[0] > 100 && pixel[2] < 60, "Distant proxy outside the host bounds was dropped");
    pixel = hostSurface(floor, true, false);
    Require(pixel[0] > 100 && pixel[2] < 60, "Invalid bounds deleted geometry instead of disabling clipping");
    pixel = hostSurface(floor, false, false);
    Require(pixel[0] > 100 && pixel[2] < 60, "Invalid host bounds removed unrelated scenery");
}

// Verify that facade clipping preserves depth parallax and room occlusion.
void ShaderFixture::CheckExteriorViewPosition()
{
    const auto saved = params;
    params = {};
    params.viewport = {1.f / 64, 1.f / 64, .00001f, 1};
    params.settings = {1, 0, 0, 0};
    params.glass = {1, 0, 0, 0};
    params.reflection = {};
    params.ambient = {1, 1, 1, 0};
    params.material.z = 2;
    params.quality.z = 1;
    params.exteriorDepth = {.1f, 1, 1};
    params.view = {};
    params.view.m[0][0] = params.view.m[1][1] = 1;
    params.view.m[2][2] = .5f;
    params.view.m[3][2] = 1;

    const Vec3 paneCenter{0, 0, 100}, inward{0, 0, -1};
    const auto clipPlane = WindowExteriorClipPlane(Mat4::Identity(), paneCenter, inward, 4);
    const unsigned greenPixel = 0xff00ff00;
    auto green = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &greenPixel, sizeof(greenPixel));
    // Position the fixture's quad, whose local Z is .5.
    const auto quad = [](Vec3 center, float halfWidth)
    {
        auto model = Mat4::Identity();
        model.m[0][0] = model.m[1][1] = halfWidth;
        model.m[0][3] = center.x;
        model.m[1][3] = center.y;
        model.m[2][3] = center.z - .5f;
        return model;
    };
    // Render the same landmark and glazing at each camera distance.
    const auto render = [&](bool clipFacade, ID3D11ShaderResourceView* roomDepth, float eyeZ = 0)
    {
        params.camera.z = eyeZ;
        params.view.m[2][3] = -.5f * eyeZ;
        params.view.m[3][3] = -eyeZ;
        params.exteriorClipPlane = clipFacade ? clipPlane : std::array<float, 4>{};
        context->PSSetShaderResources(1, 1, &nullView);
        auto* target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, blue);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        params.exteriorDepth.y = 1;
        // Draw a plane of scenery at a known distance from the eye.
        const auto draw = [&](Vec3 center, float halfWidth, ID3D11ShaderResourceView* texture)
        {
            params.model = quad(center, halfWidth);
            UploadParameters();
            context->PSSetShaderResources(0, 1, &texture);
            context->Draw(6, 0);
        };
        draw({0, 0, 300}, 320, green.srv.Get());
        draw({24, 0, 150}, 12, wood.srv.Get());
        draw({0, 0, 101}, 80, glass.srv.Get()); // Exterior glass and glow in front of the landmark.

        params.model = quad(paneCenter, 75);
        params.exteriorDepth.y = 0;
        UploadParameters();
        Composite(glass.srv.Get(), roomDepth);
    };
    render(false, depthMatch.srv.Get());
    Require(ReadPixel(32)[0] > 245, "The fixture failed to reproduce exterior glazing blocking the view");

    render(true, depthMatch.srv.Get());
    const auto center = ReadPixel(32);
    Require(center[1] > 245 && center[0] < 10, "The facade plane did not clip its own glazing");
    const auto nearby = ReadPixel(38);
    Require(nearby[0] > 100 && nearby[1] < 100,
            "The nearby exterior landmark was cut at the facade");
    render(true, depthMatch.srv.Get(), -120);
    const auto afterRetreat = ReadPixel(38);
    Require(afterRetreat[1] > 245 && afterRetreat[0] < 10,
            "Retreating from the pane did not shrink the projected exterior landmark");
    const auto fartherLandmark = ReadPixel(35);
    Require(fartherLandmark[0] > 100 && fartherLandmark[1] < 100,
            "The exterior landmark disappeared instead of receding");
    render(true, depthFront.srv.Get());
    Require(ReadPixel(32)[2] > 245 && ReadPixel(38)[2] > 245,
            "The clipped exterior view bypassed foreground room occlusion");
    params = saved;
    UploadParameters();
}

// Check scenery and aperture coverage with either triangle winding.
void ShaderFixture::CheckTwoSidedScenery()
{
    // Door-mapped viewpoints expose either winding of detailed scenery. Global
    // backface rejection introduced holes and missing ground in the inn view.
    // Without an identified proxy or aperture reveal, preserve both sides.
    const auto beforeSidedness = params;
    auto facade = [&](bool reverse, bool lowerHalf = false, bool reverseGlass = false)
    {
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, blue);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        params.hostClipping = {};
        params.model = params.view = Mat4::Identity();
        params.model.m[2][3] = .25f;
        UploadParameters();
        tex = diffuse.srv.Get();
        context->PSSetShaderResources(0, 1, &tex);
        context->Draw(6, 0);
        params.model.m[2][3] = .125f;
        params.model.m[0][0] = reverse ? -1.f : 1.f;
        if (lowerHalf)
        {
            params.model.m[1][1] = .5f;
            params.model.m[1][3] = -.5f;
        }
        UploadParameters();
        tex = wood.srv.Get();
        context->PSSetShaderResources(0, 1, &tex);
        context->Draw(6, 0);
        params.model = Mat4::Identity();
        params.model.m[0][0] = reverseGlass ? -1.f : 1.f;
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
    };
    for (bool reverse : {false, true})
    {
        facade(reverse);
        Require(ReadPixel(54)[0] > 100 && ReadPixel(54)[1] < 100,
                "Detailed scenery developed holes based on triangle winding");
        facade(reverse, true);
        Require(ReadPixel(54, 48)[0] > 100 && ReadPixel(54, 48)[1] < 100,
                "Ground covering the lower half of an inn window disappeared");
        Require(ReadPixel(10, 16)[0] > 200 && ReadPixel(54, 16)[1] > 200,
                "Ground fixture erased scenery above it");
        facade(reverse, false, true);
        Require(ReadPixel(54)[0] > 100 && ReadPixel(54)[1] < 100,
                "Reversed interior glass lost detailed scenery");
    }
    params = beforeSidedness;
}

// Check depth and host clipping for retained distant geometry.
void ShaderFixture::CheckRetainedLod()
{
    // Reproduce a blurry LOD wall hiding detailed scenery. Both wall sections
    // occupy one index buffer; the second is disabled by Skyrim's LOD manager.
    context->IASetInputLayout(layout.Get());
    context->VSSetShader(vs.Get(), nullptr, 0);
    params.hostClipping.x = 0;
    params.material = {0, 0, 2, 0};
    params.settings = {1, 0, 0, 0};
    params.surface = {-1, 4, 1, 0};
    params.ambient = {1, 1, 1, 0};
    params.uvTransform = {1, 1, 0, 0};
    params.quality = {0, 0, 1, 0};
    DrawScene();
    struct Segment
    {
        unsigned index, unkTriCount;
        unsigned char unkFlags;
        unsigned numTris{};
        unsigned char flags{};
    };
    const std::array<Segment, 2> lodSegments{{{0, 1, 1}, {3, 1, 0}}};
    const unsigned short indices[]{0, 1, 2, 3, 4, 5};
    D3D11_BUFFER_DESC id{};
    id.ByteWidth = sizeof(indices);
    id.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ii{indices, 0, 0};
    ComPtr<ID3D11Buffer> lodIndices;
    CheckD3D(device->CreateBuffer(&id, &ii, &lodIndices));
    context->IASetIndexBuffer(lodIndices.Get(), DXGI_FORMAT_R16_UINT, 0);
    auto drawLOD = [&](bool selected, bool wholeCache = false)
    {
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        params.model.m[2][3] = .125f;
        UploadParameters();
        auto* lowDetail = wood.srv.Get();
        context->PSSetShaderResources(0, 1, &lowDetail);
        if (selected)
        {
            const std::array<Segment, 2> cachedSegments{{{0, 0, 0, 2, 1}, {0, 0, 0, 0, 0}}};
            const auto source =
                wholeCache ? std::span<const Segment>(cachedSegments) : std::span<const Segment>(lodSegments);
            const auto ranges = VisibleSegments(source, 6, false, !wholeCache);
            Require(bool(ranges), "Invalid LOD fixture");
            for (const auto& range : *ranges)
            {
                context->DrawIndexed(range.count, range.first, 0);
            }
        }
        else
        {
            context->DrawIndexed(6, 0, 0);
        }
        params.model = Mat4::Identity();
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
    };
    drawLOD(false);
    Require(ReadPixel(54, 48)[1] < 100, "LOD overdraw regression was not reproduced");
    DrawScene();
    drawLOD(true);
    Require(ReadPixel(54, 48)[1] > 200, "Hidden low-detail wall still overwrote detailed scenery");
    Require(ReadPixel(10, 16)[0] > 100 && ReadPixel(10, 16)[1] < 100,
            "Visible distant LOD section disappeared");
    DrawScene();
    drawLOD(true, true);
    Require(ReadPixel(54, 48)[1] < 100 && ReadPixel(10, 16)[0] > 100,
            "native whole-mesh visibility cache lost a submitted distant surface");
}

// Check that distant surfaces retain depth separation and overlays.
void ShaderFixture::CheckDistantDepth()
{
    // Closely spaced roof/cap surfaces at city-scale distances collapse to the
    // same conventional float depth. The farther green surface must not overwrite
    // the nearer red one as the camera moves. Use an actual D32 depth target.
    auto reverseStateDesc = shadowStateDesc;
    reverseStateDesc.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ComPtr<ID3D11DepthStencilState> reverseState;
    CheckD3D(device->CreateDepthStencilState(&reverseStateDesc, &reverseState));
    auto overlayDepthDesc = reverseStateDesc;
    overlayDepthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D11DepthStencilState> overlayDepth;
    CheckD3D(device->CreateDepthStencilState(&overlayDepthDesc, &overlayDepth));
    const auto decalDesc = ExteriorRasterizer(true);
    ComPtr<ID3D11RasterizerState> decalRaster;
    CheckD3D(device->CreateRasterizerState(&decalDesc, &decalRaster));
    auto citySurfaces = [&](bool reversed, float cameraZ, float farPlane = 10000.f, bool overlay = false,
                            bool biased = true, bool foreground = false)
    {
        params = beforeLighting;
        params.hostClipping = {};
        params.shadow = {};
        params.camera = {0, 0, cameraZ, 0};
        params.exteriorDepth = {5, reversed ? 1.f : 0.f, 0, 0};
        params.ambient = {1, 0, 0, 0};
        params.sunlight = {};
        Mat4 projection{};
        projection.m[0][0] = projection.m[1][1] = 1;
        projection.m[2][2] = farPlane / (farPlane - 5);
        projection.m[2][3] = -5 * farPlane / (farPlane - 5);
        projection.m[3][2] = 1;
        auto cameraOffset = Mat4::Identity();
        cameraOffset.m[2][3] = -cameraZ;
        cameraOffset.m[0][3] = cameraZ * .25f;
        params.view = projection * cameraOffset;
        context->PSSetShaderResources(1, 1, &nullView);
        context->PSSetShaderResources(12, 1, &nullView);
        context->PSSetShaderResources(15, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, shadowDSV.Get());
        context->ClearRenderTargetView(target, blue);
        context->ClearDepthStencilView(shadowDSV.Get(), D3D11_CLEAR_DEPTH, reversed ? 0.f : 1.f, 0);
        context->OMSetDepthStencilState(reversed ? reverseState.Get() : shadowState.Get(), 0);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        auto* solid = glass.srv.Get();
        context->PSSetShaderResources(0, 1, &solid);
        auto* paneDepth = depthMatch.srv.Get();
        context->PSSetShaderResources(2, 1, &paneDepth);
        params.model = Mat4::Identity();
        params.model.m[0][0] = params.model.m[1][1] = 6000;
        params.model.m[2][3] = 5999.5f;
        UploadParameters();
        context->Draw(6, 0);
        params.model.m[2][3] += overlay ? .002f : .01f;
        params.ambient = {0, 1, 0, 0};
        if (overlay)
        {
            context->RSSetState(biased ? decalRaster.Get() : raster.Get());
            context->OMSetDepthStencilState(overlayDepth.Get(), 0);
        }
        UploadParameters();
        context->Draw(6, 0);
        context->RSSetState(raster.Get());
        if (foreground)
        {
            context->OMSetDepthStencilState(reverseState.Get(), 0);
            params.model.m[2][3] = 5999.5f - .004f;
            params.ambient = {0, 0, 1, 0};
            UploadParameters();
            context->Draw(6, 0);
        }
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->OMSetDepthStencilState(nullptr, 0);
        params = beforeLighting;
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
        return ReadPixel(32);
    };
    unsigned collapsed = 0;
    for (unsigned step = 0; step < 16; ++step)
    {
        const auto old = citySurfaces(false, step * .03125f);
        collapsed += old[1] > old[0];
        const auto stable = citySurfaces(true, step * .03125f);
        Require(stable[0] > 245 && stable[1] < 5,
                "Distant building cap lost depth ownership during camera movement");
    }
    Require(collapsed > 0, "Conventional distant-surface depth collision was not reproduced");
    const auto clippedCity = citySurfaces(false, 0, 1000), visibleCity = citySurfaces(true, 0, 1000);
    Require(clippedCity[2] > 245 && visibleCity[0] > 245 && visibleCity[2] < 5,
            "Room far plane still cut away retained building tops");
    unsigned missedOverlays = 0;
    for (unsigned step = 0; step < 32; ++step)
    {
        const float movement = (int(step) - 16) * 1.17f;
        const auto oldOverlay = citySurfaces(true, movement, 10000, true, false);
        missedOverlays += oldOverlay[0] > 245;
        const auto stableOverlay = citySurfaces(true, movement, 10000, true);
        Require(stableOverlay[1] > 245 && stableOverlay[0] < 5,
                "Coplanar building decal lost its base during camera movement");
        const auto foregroundLayer = citySurfaces(true, movement, 10000, true, true, true);
        Require(foregroundLayer[2] > 245 && foregroundLayer[1] < 5,
                "Biased building decal overwrote foreground depth");
    }
    Require(missedOverlays > 0, "Missing source decal depth bias was not reproduced");
}

// Check coverage and color when exterior samples resolve to display pixels.
void ShaderFixture::CheckSpatialResolve()
{
    // Spatial resolve is complete on the first frame, even after a camera cut.
    // Deliberately changing engine jitter must not move a diagonal roof silhouette
    // in the after-TAA compositor. Compare the entire image, not a center pixel.
    auto spatialExterior = MakeTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, 128, 128, nullptr, 0, true);
    auto linearDesc = sd;
    linearDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    ComPtr<ID3D11SamplerState> spatialSampler;
    CheckD3D(device->CreateSamplerState(&linearDesc, &spatialSampler));
    auto* spatialSampling = spatialSampler.Get();
    context->PSSetSamplers(1, 1, &spatialSampling);
    stableLens = Mat4::Identity();
    stableLens.m[2][2] = .75f;
    stableLens.m[2][3] = -.1f;
    stableLens.m[3][2] = 1;
    stableLens.m[3][3] = 0;
    auto roofFrame = [&](unsigned phase, bool stabilize)
    {
        params = beforeLighting;
        params.hostClipping = {};
        params.shadow = {};
        params.ambient = {1, 0, 0, 0};
        params.sunlight = {};
        auto lens = ShiftProjection(stableLens, (int(phase % 4) - 1.5f) * .4f / 64,
                                    (int(phase / 4) - 1.5f) * .4f / 64);
        if (stabilize)
        {
            Require(StablePresentationProjection(lens, -1, 1, -1, 1, params.view),
                    "Temporal fixture camera rejected");
        }
        else
        {
            params.view = lens;
        }
        params.viewport.x = params.viewport.y = 1.f / 128;
        params.model = Mat4::Identity();
        const float c = std::cos(.63f) * .45f, s = std::sin(.63f) * .45f;
        params.model.m[0][0] = params.model.m[1][1] = c;
        params.model.m[0][1] = -s;
        params.model.m[1][0] = s;
        params.model.m[2][3] = .25f;
        context->PSSetShaderResources(1, 1, &nullView);
        target = spatialExterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, blue);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        D3D11_VIEWPORT spatialViewport{0, 0, 128, 128, 0, 1};
        context->RSSetViewports(1, &spatialViewport);
        auto* solid = glass.srv.Get();
        context->PSSetShaderResources(0, 1, &solid);
        auto* paneDepth = depthMatch.srv.Get();
        context->PSSetShaderResources(2, 1, &paneDepth);
        UploadParameters();
        context->Draw(6, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->RSSetViewports(1, &viewport);
        params = beforeLighting;
        UploadParameters();
        std::swap(exterior, spatialExterior);
        Composite(glass.srv.Get(), depthMatch.srv.Get());
        std::swap(exterior, spatialExterior);
        return ReadImage();
    };
    const auto firstSpatial = roofFrame(0, true);
    unsigned blendedPixels = 0, unstablePhases = 0;
    for (unsigned i = 0; i < firstSpatial.size(); i += 4)
    {
        blendedPixels += firstSpatial[i] > 5 && firstSpatial[i] < 245 && firstSpatial[i + 2] > 5;
    }
    Require(blendedPixels > 20, "First exterior frame had no spatial antialiasing at roof edges");
    const auto oldRoof = roofFrame(0, false);
    for (unsigned phase = 1; phase < 16; ++phase)
    {
        Require(roofFrame(phase, true) == firstSpatial,
                "Exterior silhouette flickered across temporal jitter phases");
        unstablePhases += roofFrame(phase, false) != oldRoof;
    }
    Require(unstablePhases > 0, "After-TAA projection shimmer was not reproduced");
    // The depth query must follow engine jitter while presentation stays stable.
    std::array<float, 64 * 64> shiftedDepth;
    shiftedDepth.fill(.25f);
    for (unsigned y = 0; y < 64; ++y)
    {
        shiftedDepth[y * 64 + 33] = .5f;
    }
    auto jitterDepth = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, shiftedDepth.data(), 64 * sizeof(float));
    context->PSSetShaderResources(1, 1, &nullView);
    const float depthFixtureColor[]{1, 0, 0, 1};
    context->ClearRenderTargetView(exterior.rtv.Get(), depthFixtureColor);
    params = beforeLighting;
    UploadParameters();
    Composite(glass.srv.Get(), jitterDepth.srv.Get());
    const auto missedDepth = ReadPixel(32);
    params.depthJitter.x = 1.f / 64;
    UploadParameters();
    Composite(glass.srv.Get(), jitterDepth.srv.Get());
    const auto matchedDepth = ReadPixel(32);
    Require(missedDepth[2] > 245 && matchedDepth[0] > missedDepth[0] + 50,
            "Stable pane projection sampled the wrong jittered game-depth pixel");
    params = beforeLighting;
    UploadParameters();
}
} // namespace shader_test
