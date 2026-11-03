#include "ShaderFixture.h"
namespace shader_test
{
void ShaderFixture::CheckIndividualWindowViews()
{
    const auto saved = params;
    params = beforeLighting;
    params.hostClipping = {};
    params.material.z = 2;
    params.reflection.w = 0;
    params.camera = {0, -100, 100, 0};
    params.exteriorDepth.z = 1;
    params.view = {};
    params.view.m[0][0] = .01f;
    params.view.m[1][2] = .01f;
    params.view.m[1][3] = -1;
    params.view.m[2][1] = .0025f;
    params.view.m[2][3] = .5f;
    params.view.m[3][3] = 1;
    // Two room windows are much closer together and at different setbacks
    // than the outdoor ones. A common door transform misses both landmarks.
    const WindowSurface inside[]{{{-60, 0, 100}, {0, 1, 0}, 60, 160}, {{60, 0, 100}, {0, 1, 0}, 60, 160}};
    const WindowSurface outside[]{{{-300, 500, 100}, {0, 1, 0}, 60, 160},
                                  {{300, 700, 100}, {0, 1, 0}, 60, 160}};
    const unsigned redPixel = 0xff0000ff, greenPixel = 0xff00ff00;
    auto red = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &redPixel, 4);
    auto green = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &greenPixel, 4);
    ID3D11ShaderResourceView* colors[]{red.srv.Get(), green.srv.Get()};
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
        for (unsigned window = 0; window < 2; ++window)
        {
            context->PSSetShaderResources(1, 1, &nullView);
            context->PSSetShaderResources(7, 1, &nullView);
            auto* openingTarget = entries.rtv.Get();
            context->OMSetRenderTargets(1, &openingTarget, nullptr);
            const float emptyOpening[4]{};
            context->ClearRenderTargetView(openingTarget, emptyOpening);
            context->OMSetBlendState(nullptr, nullptr, ~0u);
            params.model = plane(inside[window].center, inside[window].width, inside[window].height);
            UploadParameters();
            context->PSSetShader(entryPS.Get(), nullptr, 0);
            context->PSSetShaderResources(2, 1, &depth);
            context->Draw(6, 0);
            auto* target = exterior.rtv.Get();
            context->OMSetRenderTargets(1, &target, nullptr);
            auto* openingView = entries.srv.Get();
            context->PSSetShaderResources(7, 1, &openingView);
            context->ClearRenderTargetView(target, blue);
            context->OMSetBlendState(nullptr, nullptr, ~0u);
            context->PSSetShader(scenePS.Get(), nullptr, 0);
            context->PSSetShaderResources(2, 1, &depth);
            const auto portal =
                align ? WindowPortal(inside[window], outside[window], Mat4::Identity(), 1) : Mat4::Identity();
            for (unsigned landmark = 0; landmark < 2; ++landmark)
            {
                params.model = portal * plane(outside[landmark].center + Vec3{0, 100, 0}, 70, 180);
                UploadParameters();
                context->PSSetShaderResources(0, 1, &colors[landmark]);
                context->Draw(6, 0);
                // An opaque captured glass layer sits exactly at the matched
                // outdoor opening; it must not cover the farther landmark.
                params.model = portal * plane(outside[landmark].center, 70, 180);
                UploadParameters();
                auto* opaqueGlass = wood.srv.Get();
                context->PSSetShaderResources(0, 1, &opaqueGlass);
                context->Draw(6, 0);
            }
            params.model = plane(inside[window].center, inside[window].width, inside[window].height);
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
    params = saved;
    UploadParameters();
}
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

void ShaderFixture::CheckWindowReveals()
{
    // Oblique view of an actual 3D opening: a short orthogonal reveal clears
    // linked-shell backing, while a floor below the glass remains in the view.
    entries = MakeTexture(DXGI_FORMAT_R32G32B32A32_FLOAT, 64, 64, nullptr, 0, true);
    auto oblique = Mat4::Identity();
    oblique.m[1][2] = 1;
    oblique.m[1][3] = -.5f;
    auto makeEntries = [&](bool verified = true, bool foreground = false, bool halfMask = false)
    {
        context->PSSetShaderResources(7, 1, &nullView);
        target = entries.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        const float empty[4]{};
        context->ClearRenderTargetView(target, empty);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(entryPS.Get(), nullptr, 0);
        params.view = oblique;
        params.model = Mat4::Identity();
        params.model.m[0][0] = params.model.m[1][1] = .5f;
        params.material.z = verified ? (halfMask ? 1.f : 2.f) : 0.f;
        UploadParameters();
        auto* depthView = foreground ? depthFront.srv.Get() : depthMatch.srv.Get();
        context->PSSetShaderResources(2, 1, &depthView);
        context->Draw(6, 0);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        auto* entryView = entries.srv.Get();
        context->PSSetShaderResources(7, 1, &entryView);
        entryDepth = depthMatch.srv.Get();
        context->PSSetShaderResources(2, 1, &entryDepth);
    };
    auto reveal = [&](Mat4 backing, bool owned = true, bool landscape = false, bool transparent = false,
                      bool valid = true, float depth = 128)
    {
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, blue);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        params.view = oblique;
        params.quality.z = 512;
        params.hostClipping = {};
        params.hostVolume = MakeHostVolume(Mat4::Identity(), {-2, -2, 0}, {2, 2, 2}, 0).worldToBox;
        params.model = Mat4::Identity();
        params.model.m[2][3] = .375f;
        UploadParameters();
        tex = diffuse.srv.Get();
        context->PSSetShaderResources(0, 1, &tex);
        context->Draw(6, 0);
        params.model = backing;
        params.hostClipping = {
            0, ClipHostReveal(owned, false, landscape, transparent, valid, depth) ? 1.f : 0.f, depth, 1};
        UploadParameters();
        tex = wood.srv.Get();
        context->PSSetShaderResources(0, 1, &tex);
        context->Draw(6, 0);
        params.model = params.view = Mat4::Identity();
        params.material.z = 2;
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
    };
    auto backing = Mat4::Identity();
    backing.m[2][3] = 81.f / 512;
    makeEntries();
    reveal(backing, false);
    Require(ReadPixel(44)[1] < 100, "Detailed wooden obstruction was not reproduced");
    reveal(backing);
    Require(ReadPixel(20)[0] > 200 && ReadPixel(44)[1] > 200,
            "81-unit linked-shell backing still covered the opening");
    Require(ReadPixel(4)[0] > 100 && ReadPixel(4)[1] < 100,
            "The reveal erased shell geometry beside the aperture");
    backing.m[0][0] = -1;
    reveal(backing);
    Require(ReadPixel(44)[1] > 200, "Reveal depended on triangle winding");
    reveal(backing, false, true);
    Require(ReadPixel(44)[0] > 100 && ReadPixel(44)[1] < 100, "Reversed terrain was deleted or had holes");
    reveal(backing, true, true);
    Require(ReadPixel(44)[1] < 100, "Landscape sharing host ownership was clipped");
    reveal(backing, true, false, true);
    Require(ReadPixel(44)[1] < 100, "Transparent scenery was treated as structural backing");
    reveal(backing, true, false, false, false);
    Require(ReadPixel(44)[1] < 100, "Invalid host bounds enabled a reveal");
    reveal(backing, true, false, false, true, 0);
    Require(ReadPixel(44)[1] < 100, "A disabled reveal still removed geometry");
    backing.m[0][0] = 1;
    backing.m[2][3] = 192.f / 512;
    reveal(backing);
    Require(ReadPixel(44)[1] < 100, "Host geometry beyond the reveal depth was removed");
    auto below = Mat4::Identity();
    below.m[1][1] = below.m[2][2] = 0;
    below.m[1][3] = -.6f;
    below.m[2][1] = .1f;
    below.m[2][3] = .7f;
    reveal(below);
    Require(ReadPixel(32, 45)[0] > 100 && ReadPixel(32, 45)[1] < 100,
            "A host floor below the opening was cut when viewed obliquely");
    backing = Mat4::Identity();
    backing.m[2][3] = 35.f / 512;
    makeEntries(false);
    reveal(backing);
    Require(ReadPixel(44)[1] < 100, "An unverified pane enabled geometry removal");
    makeEntries(true, true);
    reveal(backing);
    Require(ReadPixel(44)[1] < 100, "A pane hidden by foreground geometry enabled a reveal");
    const unsigned char revealMaskPixels[]{255, 0};
    auto revealMask = MakeTexture(DXGI_FORMAT_R8_UNORM, 2, 1, revealMaskPixels, 2);
    auto* revealMaskView = revealMask.srv.Get();
    context->PSSetShaderResources(3, 1, &revealMaskView);
    makeEntries(true, false, true);
    reveal(backing);
    Require(ReadPixel(20)[0] > 200 && ReadPixel(44)[1] < 100,
            "The reveal ignored the verified glass/leading mask");
    context->PSSetShaderResources(7, 1, &nullView);
    params.quality.z = 1;
}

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
    auto drawLOD = [&](bool selected)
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
            const auto ranges = VisibleSegments(std::span<const Segment>(lodSegments), 6, false);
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
}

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
