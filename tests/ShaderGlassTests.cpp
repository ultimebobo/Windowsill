// Exercise aperture coverage, room occlusion, and glass shading through the production shaders.
#include "ShaderFixture.h"
#include "rendering/WindowOcclusion.h"
#include "rendering/ProjectionPolicy.h"
namespace shader_test
{
// Keep high-altitude panes transparent across jitter samples while respecting nearby room depth.
void ShaderFixture::CheckPerspectivePaneOcclusion()
{
    const auto saved = params;
    auto neutralExterior = MakeTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, 64, 64, nullptr, 0, true);
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, neutralExterior);
    const float white[]{1, 1, 1, 1};
    context->ClearRenderTargetView(exterior.rtv.Get(), white);
    params.settings = {1, 0, 0, 0};
    params.material.z = 2;
    params.reflection.w = 0;
    params.viewport.z = .00015f;
    params.quality.x = 3;
    constexpr float nearPlane = 15;
    constexpr float farPlane = 350000;
    const float depthScale = farPlane / (farPlane - nearPlane);
    const float depthOffset = -nearPlane * depthScale;
    // Exercise the precision of room depth in a high-altitude interior with a pitched camera.
    const Vec3 cameraOrigin{-2048, 4096, 116000};
    constexpr float pitch = .47f;
    auto cameraToRoom = Mat4::Identity();
    cameraToRoom.m[1][1] = cameraToRoom.m[2][2] = std::cos(pitch);
    cameraToRoom.m[1][2] = -std::sin(pitch);
    cameraToRoom.m[2][1] = std::sin(pitch);
    cameraToRoom.m[0][3] = cameraOrigin.x;
    cameraToRoom.m[1][3] = cameraOrigin.y;
    cameraToRoom.m[2][3] = cameraOrigin.z;
    Mat4 roomToCamera;
    Require(Inverse(cameraToRoom, roomToCamera), "Perspective fixture camera is singular");
    Mat4 projection;
    projection.m[0][0] = projection.m[1][1] = 1;
    projection.m[2][2] = depthScale;
    projection.m[2][3] = depthOffset;
    projection.m[3][2] = 1;
    const auto roomProjection = projection * roomToCamera;
    const Float4 eye{cameraOrigin.x, cameraOrigin.y, cameraOrigin.z, 0};
    params.depthJitter = {};
    for (float distance : {80.f, 400.f, 1200.f})
    {
        for (const auto tilt : {UVPoint{0, 0}, UVPoint{.3f, -.2f}})
        {
            params.model = Mat4::Identity();
            params.model.m[0][0] = params.model.m[1][1] = distance;
            params.model.m[2][0] = tilt.x * distance;
            params.model.m[2][1] = tilt.y * distance;
            params.model.m[2][3] = distance - .5f;
            params.model = CameraRelativeModel(cameraToRoom * params.model, cameraOrigin);
            for (unsigned resolution : {64u, 32u})
            {
                for (const auto jitter : {UVPoint{0, 0}, UVPoint{.375f, -.4375f}, UVPoint{-.375f, .4375f}})
                {
                    const auto jittered = ShiftProjection(roomProjection, 2 * jitter.x / 64,
                                                          -2 * jitter.y / 64);
                    const auto view = CameraRelativePerspective(jittered, nearPlane, farPlane);
                    Mat4 inverse;
                    Require(Inverse(view, inverse), "Perspective fixture projection is singular");
                    params.camera = eye;
                    params.apertureCenter = saved.apertureCenter;
                    ApplyGlassProjection(params, view, inverse, cameraOrigin);
                    for (float separation : {0.f, .05f, -2.f, 2.f})
                    {
                        std::vector<float> pixels(resolution * resolution);
                        for (unsigned y = 0; y < resolution; ++y)
                        {
                            for (unsigned x = 0; x < resolution; ++x)
                            {
                                const float rayX = 2 * ((x + .5f) / resolution - jitter.x / 64) - 1;
                                const float rayY = 1 - 2 * ((y + .5f) / resolution - jitter.y / 64);
                                const float surfaceDistance =
                                    (distance + separation) / (1 - tilt.x * rayX - tilt.y * rayY);
                                pixels[y * resolution + x] = depthScale + depthOffset / surfaceDistance;
                            }
                        }
                        auto depth = MakeTexture(DXGI_FORMAT_R32_FLOAT, resolution, resolution,
                                                 pixels.data(), resolution * sizeof(float));
                        UploadParameters();
                        Composite(glass.srv.Get(), depth.srv.Get());
                        for (unsigned x : {20u, 32u, 44u})
                        {
                            const auto pixel = ReadPixel(x);
                            const bool samePane = std::abs(separation) < .1f;
                            if (!(samePane ? pixel[0] > 200 : pixel[0] < 2))
                            {
                                throw std::runtime_error(
                                    "Perspective pane mismatch: distance=" + std::to_string(distance) +
                                    ", separation=" + std::to_string(separation) +
                                    ", tilt=" + std::to_string(tilt.x) +
                                    ", jitter=" + std::to_string(jitter.x) +
                                    ", resolution=" + std::to_string(resolution) +
                                    ", x=" + std::to_string(x) + ", red=" + std::to_string(pixel[0]));
                            }
                        }
                    }
                }
            }
        }
    }
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, neutralExterior);
    params = saved;
    UploadParameters();
}

// Verify fractional pane visibility when the room depth and pane use different sample grids.
void ShaderFixture::CheckJitteredPaneDepth()
{
    const auto saved = params;
    // An oblique pane has a depth gradient. Its stable display fragment and
    // the nearest jittered depth texel lie at different points on that plane.
    params.view = Mat4::Identity();
    params.model = Mat4::Identity();
    params.model.m[2][0] = .12f;
    params.model.m[2][1] = .08f;
    params.material.z = 2;
    params.viewport.z = .00015f;
    params.settings = {1, 0, 0, 0};
    params.reflection.w = 0;
    for (unsigned resolution : {64u, 32u})
    {
        for (const auto jitter : {UVPoint{0, 0}, UVPoint{.375f, -.4375f}, UVPoint{-.375f, .4375f}})
        {
            params.depthJitter = {jitter.x / 64, jitter.y / 64, 0, 0};
            for (float separation : {0.f, -.01f, .01f})
            {
                std::vector<float> pixels(resolution * resolution);
                for (unsigned y = 0; y < resolution; ++y)
                {
                    for (unsigned x = 0; x < resolution; ++x)
                    {
                        const float u = (x + .5f) / resolution - params.depthJitter.x;
                        const float v = (y + .5f) / resolution - params.depthJitter.y;
                        pixels[y * resolution + x] =
                            .5f + .12f * (2 * u - 1) + .08f * (1 - 2 * v) + separation;
                    }
                }
                auto depth = MakeTexture(DXGI_FORMAT_R32_FLOAT, resolution, resolution, pixels.data(),
                                         resolution * sizeof(float));
                UploadParameters();
                Composite(glass.srv.Get(), depth.srv.Get());
                for (unsigned x : {10u, 24u, 42u, 54u})
                {
                    const auto pixel = ReadPixel(x);
                    Require(separation == 0 ? pixel[2] < 10 : pixel[2] > 250,
                            "jittered oblique pane flashed or replaced a different depth surface");
                }
                // Room occlusion must not change the geometric opening used
                // by the private exterior; final composition handles it.
                context->PSSetShaderResources(7, 1, &nullView);
                const float zero[4]{};
                context->ClearRenderTargetView(entries.rtv.Get(), zero);
                target = entries.rtv.Get();
                context->OMSetRenderTargets(1, &target, nullptr);
                context->OMSetBlendState(nullptr, nullptr, ~0u);
                context->PSSetShader(entryPS.Get(), nullptr, 0);
                context->Draw(6, 0);
                D3D11_TEXTURE2D_DESC desc{};
                entries.texture->GetDesc(&desc);
                desc.Usage = D3D11_USAGE_STAGING;
                desc.BindFlags = 0;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ComPtr<ID3D11Texture2D> readback;
                CheckD3D(device->CreateTexture2D(&desc, nullptr, &readback));
                context->CopyResource(readback.Get(), entries.texture.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                CheckD3D(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped));
                float normal[4];
                std::memcpy(normal, static_cast<char*>(mapped.pData) + 32 * mapped.RowPitch + 24 * 16, 16);
                context->Unmap(readback.Get(), 0);
                Require(std::abs(normal[2]) > .9f,
                        "room depth closed a geometric opening before final composition");
            }
        }
    }
    params = saved;
    UploadParameters();
}

// Verify that the composite uses the rendered depth rectangle and retains scene highlights.
void ShaderFixture::CheckSceneComposition()
{
    const auto saved = params;
    params.view = params.model = Mat4::Identity();
    params.settings = {1.5f, 0, 0, 0};
    params.material.z = 2;
    params.reflection.w = 0;
    params.quality = {0, 0, 1, 1};
    params.exteriorDepth.w = 1;
    params.depthJitter = {0, 0, 32, 40};
    std::array<float, 64 * 64> depthPixels;
    depthPixels.fill(.25f);
    for (unsigned y = 0; y < 40; ++y)
    {
        for (unsigned x = 16; x < 32; ++x)
        {
            depthPixels[y * 64 + x] = .5f;
        }
    }
    auto depth = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, depthPixels.data(), 64 * sizeof(float));
    auto sceneColor = MakeTexture(DXGI_FORMAT_R32G32B32A32_FLOAT, 64, 64, nullptr, 0, true);
    auto brightExterior = MakeTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, 64, 64, nullptr, 0, true);
    const float highlight[]{2, .5f, .25f, 1};
    context->ClearRenderTargetView(brightExterior.rtv.Get(), highlight);
    std::swap(output, sceneColor);
    std::swap(exterior, brightExterior);
    UploadParameters();
    Composite(glass.srv.Get(), depth.srv.Get());

    D3D11_TEXTURE2D_DESC desc{};
    output.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    CheckD3D(device->CreateTexture2D(&desc, nullptr, &readback));
    context->CopyResource(readback.Get(), output.texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    CheckD3D(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    const auto* row = reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData) +
                                                     32 * mapped.RowPitch);
    const float occludedRed = row[12 * 4];
    const float visibleRed = row[48 * 4];
    context->Unmap(readback.Get(), 0);
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(output, sceneColor);
    std::swap(exterior, brightExterior);
    params = saved;
    UploadParameters();
    Require(occludedRed < .01f && visibleRed > 1.9f,
            "scene composite sampled outside the active depth rectangle or compressed highlights");
}

// Composite two packed eyes with opposing occluders and a shared eye-local exterior target.
void ShaderFixture::CheckStereoComposition()
{
    const auto saved = params;
    params.view = params.model = params.inverseView = Mat4::Identity();
    params.material.z = 2;
    params.reflection.w = 0;
    params.quality = {3, 0, 1, 0};
    params.exteriorDepth.w = 1;
    params.depthJitter = {0, 0, 24, 48};
    std::array<float, 64 * 64> depths;
    std::array<std::uint32_t, 64 * 64> scenery;
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            depths[y * 64 + x] = y < 48 && (x < 12 || (x >= 36 && x < 48)) ? .5f : .25f;
            scenery[y * 64 + x] = x < 32 ? 0xff0000ff : 0xff00ff00;
        }
    }
    const auto stereoDepth = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, depths.data(), 64 * sizeof(float));
    auto eyeScenery = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, scenery.data(), 64 * sizeof(std::uint32_t));
    std::swap(exterior, eyeScenery);
    for (unsigned eye = 0; eye < 2; ++eye)
    {
        const auto color = SceneViewportForEye(48, 48, 2, eye);
        const D3D11_VIEWPORT viewport{float(color.x), 0, float(color.width), float(color.height), 0, 1};
        context->RSSetViewports(1, &viewport);
        params.viewport.x = 1.f / color.width;
        params.viewport.y = 1.f / color.height;
        params.sceneOriginX = float(color.x);
        UploadParameters();
        Composite(glass.srv.Get(), stereoDepth.srv.Get(), eye != 0);
    }
    const auto leftVisible = ReadPixel(6), leftOccluded = ReadPixel(18);
    const auto rightOccluded = ReadPixel(30), rightVisible = ReadPixel(42);
    const auto unused = ReadPixel(52);
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    context->RSSetViewports(1, &viewport);
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, eyeScenery);
    params = saved;
    UploadParameters();
    Require(leftVisible[0] > 220 && rightVisible[1] > 220,
            "an eye sampled the wrong exterior location or failed to composite");
    Require(leftOccluded[2] > 250 && rightOccluded[2] > 250 && unused[2] > 250,
            "the composite crossed an eye's depth region or the active viewport");
}

// Verify fractional border coverage without carving holes into the private scenery.
void ShaderFixture::CheckWindowBorderCoverage()
{
    const auto saved = params;
    params.view = params.model = Mat4::Identity();
    params.settings = {1, 0, 0, 0};
    params.material.z = 2;
    params.reflection.w = 0;
    params.hostClipping = {};
    params.exteriorDepth.z = 1;
    params.quality.x = 0;
    // Keep these checks independent of the shared exterior fixture's colors.
    auto borderExterior = MakeTexture(DXGI_FORMAT_R16G16B16A16_FLOAT, 64, 64, nullptr, 0, true);
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, borderExterior);
    context->PSSetShaderResources(7, 1, &nullView);
    std::array<float, 64 * 64> depths;
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            depths[y * 64 + x] = x < 32 ? .25f : .5f;
        }
    }
    auto depth = MakeTexture(DXGI_FORMAT_R32_FLOAT, 64, 64, depths.data(), 64 * sizeof(float));
    auto* depthView = depth.srv.Get();
    const float red[]{1, 0, 0, 1};
    const auto drawBorder = [&](float jitter)
    {
        context->PSSetShaderResources(1, 1, &nullView);
        context->ClearRenderTargetView(exterior.rtv.Get(), red);
        params.depthJitter = {jitter / 64, 0, 0, 0};
        params.model = Mat4::Identity();
        UploadParameters();
        Composite(glass.srv.Get(), depthView);
        Require(ReadPixel(29)[2] > 250 && ReadPixel(35)[0] > 250,
                "border reconstruction leaked through solid foreground or dimmed clear glass");
    };
    drawBorder(.375f);
    const auto left = ReadPixel(31);
    Require(left[0] > 85 && left[0] < 105 && left[2] > 150 && left[2] < 170,
            "window border used an all-or-nothing jittered depth sample instead of fractional coverage");
    drawBorder(-.375f);
    const auto right = ReadPixel(32);
    Require(right[0] > 150 && right[0] < 170 && right[2] > 85 && right[2] < 105,
            "opposite window border lost fractional occlusion coverage");
    // Raw retained scenery must be independent of jittered foreground depth.
    // The old pre-composite room-depth clip carved changing holes in this image.
    std::vector<unsigned char> first;
    for (float jitter : {-.4375f, 0.f, .4375f})
    {
        context->PSSetShaderResources(1, 1, &nullView);
        target = exterior.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, blue);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(scenePS.Get(), nullptr, 0);
        context->PSSetShaderResources(2, 1, &depthView);
        auto* white = glass.srv.Get();
        context->PSSetShaderResources(0, 1, &white);
        params.depthJitter.x = jitter / 64;
        params.model = Mat4::Identity();
        params.model.m[2][3] = .1f;
        params.ambient = {1, 0, 0, 0};
        params.sunlight = {};
        UploadParameters();
        context->Draw(6, 0);
        // Inspect the raw exterior through a flat, fully visible fixture pane.
        params.model = Mat4::Identity();
        params.depthJitter = {};
        UploadParameters();
        Composite(glass.srv.Get(), depthMatch.srv.Get());
        Require(ReadPixel(10)[0] > 240, "room foreground carved a hole in the private exterior");
        const auto image = ReadImage();
        if (first.empty())
        {
            first = image;
        }
        Require(image == first, "private exterior changed across room-depth jitter phases");
    }
    context->PSSetShaderResources(1, 1, &nullView);
    std::swap(exterior, borderExterior);
    params = saved;
    UploadParameters();
}

// Verify that foreground occludes glass while the visible pane transmits the exterior.
void ShaderFixture::CheckGlassOcclusion()
{
    // Restore the exterior fixture for glass, foreground, and weather checks.
    context->PSSetShaderResources(1, 1, &nullView);
    target = exterior.rtv.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(nullptr, nullptr, ~0u);
    context->PSSetShader(scenePS.Get(), nullptr, 0);
    params.hostVolume = host.worldToBox;
    params.hostClipping = {1, 0, 0, 0};
    params.model.m[2][3] = .25f;
    UploadParameters();
    tex = diffuse.srv.Get();
    context->PSSetShaderResources(0, 1, &tex);
    context->Draw(6, 0);
    params.model = Mat4::Identity();
    UploadParameters();
    WindowOcclusion history;
    history.BeginView();
    Require(history.NeedsScenery(*context.Get(), 1), "New pane started hidden");
    history.Measure(*device.Get(), *context.Get(), 1,
                    [&] { Composite(glass.srv.Get(), depthFront.srv.Get()); });
    Require(ReadPixel(10)[2] > 250, "Foreground depth did not occlude pane");
    history.BeginView();
    Require(!history.NeedsScenery(*context.Get(), 1), "Occluded pane still requested an exterior pass");
    Require(history.NeedsScenery(*context.Get(), 2), "Hidden pane suppressed its neighbor");
    params.stainedGlass.z = 1;
    UploadParameters();
    history.Measure(*device.Get(), *context.Get(), 1,
                    [&] { Composite(glass.srv.Get(), depthMatch.srv.Get()); });
    Require(ReadPixel(10)[2] > 250, "Visibility probe overwrote the room");
    history.BeginView();
    Require(history.NeedsScenery(*context.Get(), 1), "Uncovered pane remained hidden");
    params.stainedGlass.z = 0;
    UploadParameters();
    Composite(glass.srv.Get(), depthBehind.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Unrendered pane incorrectly replaced background");
    const unsigned char maskPixels[]{255, 0};
    aperture = MakeTexture(DXGI_FORMAT_R8_UNORM, 2, 1, maskPixels, 2);
    apertureView = aperture.srv.Get();
    context->PSSetShaderResources(3, 1, &apertureView);
    params.material.z = 1;
    UploadParameters();
    Composite(lead.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 150 && ReadPixel(54)[2] > 250,
            "Profile mask failed to separate black glass from painted leading");
    Composite(masked.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 150, "Opaque diffuse material-mask alpha incorrectly hid the exterior");
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 150 && ReadPixel(54)[2] > 250,
            "Dark zero-alpha glass or opaque leading handled incorrectly");
    Composite(tinted.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Profile mask overwrote foreground bars or furniture");
    Composite(tinted.srv.Get(), depthBehind.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Profile mask drew through a hidden pane");
}

// Exercise authored and generated masks across the supported aperture shapes.
void ShaderFixture::CheckProfileMasks()
{
    // Project the repeating mask at eight texels per pixel. Glass and leading
    // each occupy one pixel when aligned, but share coverage as the edge moves.
    D3D11_TEXTURE2D_DESC latticeDesc{};
    latticeDesc.Width = 256;
    latticeDesc.Height = 1;
    latticeDesc.MipLevels = 9;
    latticeDesc.ArraySize = latticeDesc.SampleDesc.Count = 1;
    latticeDesc.Format = DXGI_FORMAT_R8_UNORM;
    latticeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    latticeDesc.Usage = D3D11_USAGE_IMMUTABLE;
    std::array<std::vector<unsigned char>, 9> latticePixels;
    std::array<D3D11_SUBRESOURCE_DATA, 9> latticeData{};
    for (unsigned mip = 0, w = 256; mip < 9; ++mip, w /= 2)
    {
        latticePixels[mip].resize(w);
        for (unsigned x = 0; x < w; ++x)
        {
            latticePixels[mip][x] =
                mip ? static_cast<unsigned char>(
                          (unsigned(latticePixels[mip - 1][x * 2]) + latticePixels[mip - 1][x * 2 + 1] + 1) /
                          2)
                    : (x % 16 < 8 ? 255 : 0);
        }
        latticeData[mip] = {latticePixels[mip].data(), w, 0};
    }
    ComPtr<ID3D11Texture2D> latticeTexture;
    ComPtr<ID3D11ShaderResourceView> latticeView;
    CheckD3D(device->CreateTexture2D(&latticeDesc, latticeData.data(), &latticeTexture));
    CheckD3D(device->CreateShaderResourceView(latticeTexture.Get(), nullptr, &latticeView));
    auto* lattice = latticeView.Get();
    context->PSSetShaderResources(3, 1, &lattice);
    apertureDesc.AddressU = apertureDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    ComPtr<ID3D11SamplerState> repeatedApertureSampler;
    CheckD3D(device->CreateSamplerState(&apertureDesc, &repeatedApertureSampler));
    auto* repeatedSampling = repeatedApertureSampler.Get();
    context->PSSetSamplers(3, 1, &repeatedSampling);
    params.uvTransform = {2, 2, 0, -1};
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    auto clearGlass = ReadPixel(10);
    Require(clearGlass[0] > 200 && clearGlass[2] < 10,
            "Minified aperture blended frosted glass over the exterior at a glass center");
    Require(ReadPixel(42)[1] > 200 && ReadPixel(42)[2] < 10,
            "Repeated aperture UVs lost clear exterior transmission");
    params.uvTransform.z = 8.f / 256;
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Sharp aperture sampling overwrote the lattice");
    for (unsigned texelShift : {2u, 4u, 6u})
    {
        params.uvTransform.z = texelShift / 256.f;
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        const int originalCoverage = ReadPixel(10)[2];
        Require(std::abs(originalCoverage - int(texelShift * 32)) <= 2,
                "A moving aperture edge did not blend glass and leading by subpixel coverage");
    }
    Composite(tinted.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Antialiased aperture edge overwrote foreground depth");
    // Exercise the shipped shared Windhelm atlas through the production glass
    // shader, including the small arch and UVs outside the first texture tile.
    std::ifstream profilesFile(profilePath);
    Require(bool(profilesFile), "Missing shipped aperture profiles");
    const auto profiles = ReadApertures(profilesFile);
    const auto windhelm =
        std::find_if(profiles.begin(), profiles.end(), [](const auto& p)
                     { return p.texture == "textures/architecture/windhelm/whwindowmaps.dds"; });
    Require(windhelm != profiles.end(), "Missing Windhelm atlas profile");
    // Use the same upload resolution as DrawBindings, including downsampled pixel masks.
    const unsigned windhelmSize = std::min(windhelm->size, 2048u);
    const auto windhelmPixels = windhelm->Rasterize(windhelmSize);
    auto windhelmMask =
        MakeTexture(DXGI_FORMAT_R8_UNORM, windhelmSize, windhelmSize, windhelmPixels.data(), windhelmSize);
    auto* windhelmView = windhelmMask.srv.Get();
    context->PSSetShaderResources(3, 1, &windhelmView);
    for (const auto uv : windhelmGlass)
    {
        params.uvTransform = {0, 0, 1 + uv.x / 2048, -1 + uv.y / 2048};
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        const auto pixel = ReadPixel(10);
        Require(pixel[0] > 200 && pixel[2] < 10,
                "Shared Windhelm glass did not transmit exterior scenery with repeated UVs");
    }
    for (const auto uv : windhelmOpaque)
    {
        params.uvTransform = {0, 0, 1 + uv.x / 2048, -1 + uv.y / 2048};
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        Require(ReadPixel(10)[2] > 250, "Windhelm aperture overwrote opaque cross, leading, frame or wall");
    }
    params.uvTransform = {0, 0, 576.f / 2048, 310.f / 2048};
    UploadParameters();
    Composite(tinted.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Windhelm arch overwrote foreground occlusion");
    // Feed the generated resource through the production glass/entry shaders.
    // The same transformed/repeated UVs and room depth must protect the trim.
    ComPtr<ID3DBlob> autoCode, autoErrors;
    CheckD3D(CompileTextureAperture(&autoCode, &autoErrors));
    ComPtr<ID3D11ComputeShader> autoCS;
    CheckD3D(device->CreateComputeShader(autoCode->GetBufferPointer(), autoCode->GetBufferSize(), nullptr,
                                         &autoCS));
    ComPtr<ID3D11ComputeShader> atlasClassifier;
    CheckD3D(CompileTextureAperture(autoCode.ReleaseAndGetAddressOf(), autoErrors.ReleaseAndGetAddressOf(),
                                   "ClassifyAtlas"));
    CheckD3D(device->CreateComputeShader(autoCode->GetBufferPointer(), autoCode->GetBufferSize(), nullptr,
                                        &atlasClassifier));
    std::array<unsigned, 64 * 64> autoPixels{};
    std::array<unsigned, 64 * 64> autoNormals{};
    autoNormals.fill(0xffff8080);
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            const unsigned gray = 80 + (x * 17 + y * 31) % 100;
            const bool stain = x >= 15 && x <= 17 && y >= 31 && y <= 33;
            autoPixels[y * 64 + x] = x >= 32 || stain ? 0xff080808 : gray * 0x010101;
            // A flat highlight enclosed by opaque junction material must not
            // create a pinhole in either composition or shell entry planes.
            if (x >= 47 && x <= 50 && y >= 31 && y <= 34)
            {
                autoPixels[y * 64 + x] = 0xffb0b0b0;
            }
            // A bright flat metal center bounded by opposite bevels must not
            // transmit scenery or create an exterior-shell entry plane.
            if (x >= 4 && x <= 12)
            {
                autoPixels[y * 64 + x] = 0xffb0b0b0;
                if (x < 7 || x > 9)
                {
                    autoNormals[y * 64 + x] = x < 7 ? 0xffff8019 : 0xffff80e5;
                }
            }
            if (x >= 34 && x <= 43)
            {
                // Low-saturation wooden atlas backing with no normal detail.
                autoPixels[y * 64 + x] = 0xff000000 | gray | ((gray - 2) << 8) | ((gray - 14) << 16);
            }
            if (x >= 56)
            {
                autoPixels[y * 64 + x] = 0xff909090;
                autoNormals[y * 64 + x] = 0xffff8049;
            }
        }
    }
    auto autoSource = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, autoPixels.data(), 256);
    auto autoNormal = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, autoNormals.data(), 256);
    ComPtr<ID3D11ShaderResourceView> autoMask;
    CheckD3D(MakeTextureAperture(device.Get(), context.Get(), autoCS.Get(), autoSource.srv.Get(),
                                 autoNormal.srv.Get(), false, &autoMask, atlasClassifier.Get()));
    auto* autoView = autoMask.Get();
    context->PSSetShaderResources(3, 1, &autoView);
    params.material.z = 1;
    params.uvTransform = {0, 0, -.75f, 1.5f};
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 200, "Generated mask left original glass at a dark stain under repeated UVs");
    Composite(tinted.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Generated mask overwrote foreground depth");
    params.uvTransform.z = -.25f;
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Generated mask overwrote opaque trim");
    params.uvTransform.z = -.875f;
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Generated mask transmitted scenery through a bright metal center");
    for (const float u : {.625f, .9375f})
    {
        params.uvTransform.z = u;
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        Require(ReadPixel(10)[2] > 250, "Generated mask transmitted scenery through wood or a shallow bevel");
    }
    auto readEntryAt = [&](unsigned x)
    {
        context->PSSetShaderResources(7, 1, &nullView);
        target = entries.rtv.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        const float empty[4]{};
        context->ClearRenderTargetView(target, empty);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->PSSetShader(entryPS.Get(), nullptr, 0);
        auto* d = depthMatch.srv.Get();
        context->PSSetShaderResources(2, 1, &d);
        UploadParameters();
        context->Draw(6, 0);
        D3D11_TEXTURE2D_DESC desc{};
        entries.texture->GetDesc(&desc);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> readback;
        CheckD3D(device->CreateTexture2D(&desc, nullptr, &readback));
        context->CopyResource(readback.Get(), entries.texture.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        CheckD3D(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &m));
        std::array<float, 4> entry{};
        std::memcpy(entry.data(), static_cast<char*>(m.pData) + 32 * m.RowPitch + x * 16, 16);
        context->Unmap(readback.Get(), 0);
        return entry;
    };
    // EntryPS shares the generated mask; sample glass then leading at the center.
    auto autoEntry = [&](float u)
    {
        params.uvTransform = {0, 0, u, .5f};
        return readEntryAt(32);
    };
    Require(std::abs(autoEntry(.25f)[2]) > .9f && autoEntry(.75f)[2] == 0 && autoEntry(.125f)[2] == 0 &&
                autoEntry(.625f)[2] == 0 && autoEntry(.9375f)[2] == 0,
            "Generated mask did not constrain exterior-shell entry planes");
    // Muted blue and frosted yellow glass must open both the composition and
    // shell entry mask, with broad flat dark metal between them.
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            const bool metal = x >= 24 && x < 40;
            const unsigned shade = (x * 31 + y * 17) % 32;
            autoPixels[y * 64 + x] =
                metal    ? 0xff181818
                : x < 24 ? 0xff000000 | (76 + shade) | ((96 + shade) << 8) | ((104 + shade) << 16)
                         : 0xff000000 | (132 + shade) | ((134 + shade) << 8) | ((110 + shade) << 16);
            autoNormals[y * 64 + x] =
                metal ? 0xffff8080
                      : 0xffff0000 | ((116 + (x * 7 + y * 13) % 24) << 8) | (116 + (x * 11 + y * 3) % 24);
        }
    }
    auto tintedSource = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, autoPixels.data(), 256);
    auto frostedNormal = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, autoNormals.data(), 256);
    ComPtr<ID3D11ShaderResourceView> tintedMask;
    CheckD3D(MakeTextureAperture(device.Get(), context.Get(), autoCS.Get(), tintedSource.srv.Get(),
                                 frostedNormal.srv.Get(), false, &tintedMask, atlasClassifier.Get()));
    autoView = tintedMask.Get();
    context->PSSetShaderResources(3, 1, &autoView);
    for (const float u : {.125f, .5f, .875f})
    {
        const bool metal = u == .5f;
        params.uvTransform = {0, 0, u, .5f};
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        Require(metal ? ReadPixel(10)[2] > 250 : ReadPixel(10)[0] > 200,
                "Tinted automatic aperture failed to separate glass from dark metal in composition");
        Require(metal ? autoEntry(u)[2] == 0 : std::abs(autoEntry(u)[2]) > .9f,
                "Tinted automatic aperture failed to separate glass from dark metal in shell entries");
    }
    const auto solitude =
        std::find_if(profiles.begin(), profiles.end(), [](const auto& p)
                     { return p.texture == "textures/architecture/solitude/swindow03.dds"; });
    Require(solitude != profiles.end(), "Missing Blue Palace shared atlas profile");
    const unsigned solitudeSize = std::min(solitude->size, 2048u);
    const auto solitudePixels = solitude->Rasterize(solitudeSize);
    auto solitudeMask =
        MakeTexture(DXGI_FORMAT_R8_UNORM, solitudeSize, solitudeSize, solitudePixels.data(), solitudeSize);
    auto* solitudeView = solitudeMask.srv.Get();
    context->PSSetShaderResources(3, 1, &solitudeView);
    for (const auto uv : solitudeGlass)
    {
        params.uvTransform = {0, 0, -1 + uv.x / 2048, 1 + uv.y / 2048};
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        Require(ReadPixel(10)[0] > 200, "Solitude glass did not transmit exterior with repeated UVs");
    }
    for (const auto uv : solitudeOpaque)
    {
        params.uvTransform = {0, 0, uv.x / 2048, uv.y / 2048};
        UploadParameters();
        Composite(tinted.srv.Get(), depthMatch.srv.Get());
        Require(ReadPixel(10)[2] > 250, "Solitude leading or stone overwritten");
    }
    params.uvTransform = {0, 0, 1230.f / 2048, 1400.f / 2048};
    UploadParameters();
    Composite(tinted.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Solitude glass overwrote foreground");
    params.uvTransform = {1, 1, 0, 0};
    // Magnify one mask texel to eight display pixels. The glass should fade
    // into the leading, and the weather aperture must include that fade.
    const unsigned char edgePixels[]{255, 255, 255, 255, 0, 0, 0, 0};
    auto closeMask = MakeTexture(DXGI_FORMAT_R8_UNORM, 8, 1, edgePixels, 8);
    auto* closeView = closeMask.srv.Get();
    context->PSSetShaderResources(3, 1, &closeView);
    context->PSSetSamplers(3, 1, &apertureSampling);
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(25)[2] == 0 && ReadPixel(38)[2] == 255,
            "Close-up feather spilled into solid glass or leading");
    Require(ReadPixel(27)[2] > 10 && ReadPixel(36)[2] < 245,
            "Close-up aperture still followed the narrow mask texel edge");
    Require(std::abs(readEntryAt(36)[2]) > .9f && readEntryAt(38)[2] == 0,
            "The weather aperture did not follow the feathered glass");

    // A one-texel opaque bar between broad panes must remain opaque when
    // magnified, rather than losing its center to the cubic reconstruction.
    const unsigned char barPixels[]{255, 255, 255, 255, 0, 255, 255, 255};
    auto narrowBar = MakeTexture(DXGI_FORMAT_R8_UNORM, 8, 1, barPixels, 8);
    auto* narrowView = narrowBar.srv.Get();
    context->PSSetShaderResources(3, 1, &narrowView);
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(35)[2] > 230 && ReadPixel(36)[2] > 230,
            "Magnification made the center of a thin opaque bar translucent");
    Require(ReadPixel(20)[2] == 0 && ReadPixel(52)[2] == 0,
            "Protecting a magnified bar closed adjacent panes");

    // With no texture mask, the inset in room space drives both passes.
    const auto saved = params;
    params.material.z = 0;
    params.apertureCenter = {0, 0, .5f, .75f};
    params.apertureRight = {1, 0, 0, .75f};
    context->PSSetShaderResources(3, 1, &nullView);
    UploadParameters();
    Composite(tinted.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(4)[2] > 250 && ReadPixel(32)[2] < 10 && ReadPixel(60)[2] > 250,
            "estimated aperture did not reveal the exterior only within the inset");
    Require(readEntryAt(4)[2] == 0 && std::abs(readEntryAt(32)[2]) > .9f,
            "precipitation did not use the estimated aperture");
    Composite(tinted.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(32)[2] > 250, "estimated aperture overwrote room foreground");
    params = saved;
    UploadParameters();
    context->PSSetShaderResources(3, 1, &apertureView);
}

// Verify view-dependent reflection intensity and roughness.
void ShaderFixture::CheckGlassReflections()
{
    params.settings.z = 1;
    params.reflection = {0, 1, 0, 0};
    UploadParameters();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    auto straight = ReadPixel(10);
    params.camera = {100, 0, .5f, 0};
    UploadParameters();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    auto grazing = ReadPixel(10);
    Require(straight[0] > 200 && grazing[1] > 230 && grazing[0] < 20,
            "Glass lost transmission or Fresnel reflection at grazing incidence");
    const unsigned normalPixel = 0xff807fff;
    auto normal = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &normalPixel, 4);
    auto* normalView = normal.srv.Get();
    context->PSSetShaderResources(4, 1, &normalView);
    params.camera = {-.671875f, -.015625f, -1, 0};
    params.material.x = 1;
    params.glass.z = 1;
    UploadParameters();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[1] > 230 && ReadPixel(10)[0] < 90, "Glass normal map did not affect reflection");
    params.material.x = 0;
    params.glass.z = 0;
    params.camera = {100, 0, .5f, 0};
    D3D11_TEXTURE2D_DESC cubeDesc{};
    cubeDesc.Width = cubeDesc.Height = 2;
    cubeDesc.MipLevels = 2;
    cubeDesc.ArraySize = 6;
    cubeDesc.SampleDesc.Count = 1;
    cubeDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    cubeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    cubeDesc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    const unsigned greenPixels[]{0xff00ff00, 0xff00ff00, 0xff00ff00, 0xff00ff00}, bluePixel = 0xffff0000;
    std::array<D3D11_SUBRESOURCE_DATA, 12> cubeData{};
    for (unsigned i = 0; i < 6; ++i)
    {
        cubeData[i * 2] = {greenPixels, 8, 0};
        cubeData[i * 2 + 1] = {&bluePixel, 4, 0};
    }
    ComPtr<ID3D11Texture2D> cube;
    ComPtr<ID3D11ShaderResourceView> cubeView;
    CheckD3D(device->CreateTexture2D(&cubeDesc, cubeData.data(), &cube));
    CheckD3D(device->CreateShaderResourceView(cube.Get(), nullptr, &cubeView));
    auto* cubeSRV = cubeView.Get();
    context->PSSetShaderResources(5, 1, &cubeSRV);
    params.material.y = 1;
    params.glass.y = 0;
    UploadParameters();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[1] > 250, "Glass environment reflection missing");
    params.glass.y = 1;
    UploadParameters();
    Composite(glass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[2] > 250, "Glass roughness did not select filtered reflection mip");
    params.material.y = 0;
    params.settings.z = 0;
    params.camera = {0, 0, -1, 0};
    params.material.z = 2;
}

// Verify tint, transmission, and the retained original glass contribution.
void ShaderFixture::CheckGlassColorAndRetention()
{
    // Original glass colors filter the same neutral scenery per texel. Include
    // zero-alpha pigments: alpha must not erase the verified glass replacement.
    const auto beforeGlass = params;
    const unsigned pigments[]{0x001020c0, 0x00c02010}, grayDetail[]{0xff404040, 0xffc0c0c0};
    auto coloredGlass = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, pigments, 8);
    auto coloredGlassSRGB = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 2, 1, pigments, 8);
    auto texturedGlass = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, grayDetail, 8);
    params.settings.y = RenderParams{}.settings.y;
    DrawScene(glass.srv.Get());
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get());
    const auto redGlass = ReadPixel(10), blueGlass = ReadPixel(54);
    Require(redGlass[0] > 230 && redGlass[0] > redGlass[1] + 70 && redGlass[1] > 100,
            "Default source-red glass lost its visible tint or hid the exterior");
    Require(blueGlass[2] > 230 && blueGlass[2] > blueGlass[1] + 70 && blueGlass[1] > 100,
            "Glass filter ignored local source-blue texture color");
    params.material.w = 1;
    UploadParameters();
    Composite(coloredGlassSRGB.srv.Get(), depthMatch.srv.Get());
    const auto srgbRed = ReadPixel(10), srgbBlue = ReadPixel(54);
    for (unsigned i = 0; i < 3; ++i)
    {
        Require(std::abs(int(srgbRed[i]) - redGlass[i]) <= 2 &&
                    std::abs(int(srgbBlue[i]) - blueGlass[i]) <= 2,
                "Source glass tint depends on whether its texture view decodes sRGB");
    }
    params.material.w = 0;
    params.settings.y = 1;
    UploadParameters();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get());
    const auto fullRed = ReadPixel(10);
    Require(fullRed[0] > 230 && fullRed[1] < 60 && fullRed[2] < 30,
            "Full glass tint did not preserve source saturation");
    params.uvTransform.z = .5f;
    UploadParameters();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[2] > 230 && ReadPixel(10)[0] < 30,
            "Source glass filter ignored material UV transforms");
    params.uvTransform.z = 0;
    params.settings.y = RenderParams{}.settings.y;
    UploadParameters();
    Composite(texturedGlass.srv.Get(), depthMatch.srv.Get());
    const auto darkDetail = ReadPixel(10), lightDetail = ReadPixel(54);
    Require(lightDetail[0] > darkDetail[0] + 8 && darkDetail[0] > 220 && darkDetail[0] == darkDetail[1] &&
                darkDetail[1] == darkDetail[2],
            "Neutral glass lost its authored surface variation, acquired a blue cast, or became opaque");
    Composite(lead.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 220, "Black source glass became opaque");
    Composite(coloredGlass.srv.Get(), depthFront.srv.Get());
    Require(ReadPixel(10)[2] > 250 && ReadPixel(10)[0] < 2,
            "Source-colored glass overwrote foreground depth");
    params.material.z = 1;
    UploadParameters();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 230 && ReadPixel(54)[2] > 250 && ReadPixel(54)[0] < 2,
            "Source glass color overwrote opaque leading outside the aperture");
    params.material.z = 2;
    params.settings.y = 0;
    UploadParameters();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 253 && ReadPixel(10)[1] > 253 && ReadPixel(10)[2] > 253,
            "Disabling source glass tint did not restore neutral transmission");
    params.settings.y = 1;
    params.quality.x = 3;
    UploadParameters();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get());
    Require(ReadPixel(10)[0] > 253 && ReadPixel(10)[1] > 253 && ReadPixel(10)[2] > 253,
            "Exterior debug view unexpectedly included the glass filter");
    // The host already rendered the actual material. Retain its per-pixel
    // appearance over both bright and black scenery, regardless of diffuse alpha.
    params.quality.x = 0;
    params.settings.y = 0;
    params.reflection.w = RenderParams{}.reflection.w;
    params.settings.z = 0;
    params.material.z = 2;
    UploadParameters();
    std::array<unsigned, 64 * 64> originalGlass{};
    for (unsigned y = 0; y < 64; ++y)
    {
        for (unsigned x = 0; x < 64; ++x)
        {
            originalGlass[y * 64 + x] = x < 32 ? 0xff804020 : 0xffe09060;
        }
    }
    auto restoreGlass = [&]()
    { context->UpdateSubresource(output.texture.Get(), 0, nullptr, originalGlass.data(), 64 * 4, 0); };
    const float darkness[]{0, 0, 0, 0};
    context->ClearRenderTargetView(exterior.rtv.Get(), darkness);
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    const auto retainedDark = ReadPixel(10), retainedLight = ReadPixel(54);
    Require(std::abs(int(retainedDark[0]) - 11) <= 1 && std::abs(int(retainedLight[0]) - 34) <= 1 &&
                retainedLight[2] > retainedDark[2] + 25,
            "Original glass texture vanished against black scenery or opacity blended incorrectly");
    params.reflection.w = 0;
    params.stainedGlass.y = 0;
    UploadParameters();
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(ReadPixel(10)[0] == 32, "the unrevealed window did not preserve the game glass");
    params.stainedGlass.y = .5f;
    UploadParameters();
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(std::abs(int(ReadPixel(10)[0]) - 16) <= 1, "the reveal did not blend over the original glass");
    params.stainedGlass.y = 1;
    UploadParameters();
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(ReadPixel(10)[2] < 2 && ReadPixel(54)[2] < 2,
            "Zero opacity did not restore a fully replaced opening");
    params.reflection.w = 1;
    UploadParameters();
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(ReadPixel(10)[0] == 32 && ReadPixel(54)[2] == 224,
            "Full opacity failed to retain the original rendered glass");
    params.reflection.w = .35f;
    UploadParameters();
    DrawScene(glass.srv.Get());
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(ReadPixel(10)[0] > 170 && ReadPixel(54)[0] > 190 && ReadPixel(54)[2] > ReadPixel(10)[2] + 25,
            "Glass surface detail or exterior disappeared against bright scenery");
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthFront.srv.Get(), true);
    Require(ReadPixel(10)[0] == 32, "Glass opacity changed foreground depth occlusion");
    params.material.z = 1;
    UploadParameters();
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(ReadPixel(54)[0] == 96, "Glass opacity altered opaque leading");
    params.quality.x = 3;
    params.material.z = 2;
    UploadParameters();
    restoreGlass();
    Composite(coloredGlass.srv.Get(), depthMatch.srv.Get(), true);
    Require(ReadPixel(10)[0] > 253, "Glass opacity affected exterior-only debug view");
    // Classify real GPU textures, then exercise both opacity paths through GlassPS.
    ComPtr<ID3DBlob> classifierCode, classifierErrors;
    CheckD3D(CompileTextureAperture(&classifierCode, &classifierErrors, "ClassifyStainedGlass"));
    ComPtr<ID3D11ComputeShader> classifier;
    CheckD3D(device->CreateComputeShader(classifierCode->GetBufferPointer(), classifierCode->GetBufferSize(),
                                          nullptr, &classifier));
    params.quality.x = 0;
    params.reflection.w = 0.2f;
    params.stainedGlass.x = 0.75f;
    context->ClearRenderTargetView(exterior.rtv.Get(), darkness);
    // The same destination artwork must retain different fractions for ordinary and stained sources.
    for (bool stained : {false, true})
    {
        auto* source = stained ? coloredGlass.srv.Get() : texturedGlass.srv.Get();
        ComPtr<ID3D11ShaderResourceView> material;
        CheckD3D(MakeStainedGlassMaterial(device.Get(), context.Get(), classifier.Get(), source, false,
                                           nullptr, &material));
        auto* materialView = material.Get();
        context->PSSetShaderResources(19, 1, &materialView);
        UploadParameters();
        restoreGlass();
        Composite(source, depthMatch.srv.Get(), true);
        const int expected = stained ? 24 : 6;
        Require(std::abs(int(ReadPixel(10)[0]) - expected) <= 1,
                "GlassPS did not select the independent opacity from the texture palette");
        if (stained)
        {
            for (float opacity : {0.f, 1.f})
            {
                params.stainedGlass.x = opacity;
                UploadParameters();
                restoreGlass();
                Composite(source, depthMatch.srv.Get(), true);
                Require(std::abs(int(ReadPixel(10)[0]) - int(32 * opacity)) <= 1,
                        "Stained-glass opacity endpoints did not preserve or replace the artwork");
            }
            params.stainedGlass.x = .75f;
            UploadParameters();
            restoreGlass();
            Composite(source, depthFront.srv.Get(), true);
            Require(ReadPixel(10)[0] == 32, "Stained-glass opacity changed foreground depth occlusion");
            params.material.z = 1;
            UploadParameters();
            restoreGlass();
            Composite(source, depthMatch.srv.Get(), true);
            Require(ReadPixel(54)[0] == 96, "Stained-glass opacity altered opaque leading");
            params.quality.x = 3;
            params.material.z = 2;
            UploadParameters();
            DrawScene(glass.srv.Get());
            restoreGlass();
            Composite(source, depthMatch.srv.Get(), true);
            Require(ReadPixel(10)[0] > 253, "Stained-glass opacity affected exterior debug view");
        }
    }
    ID3D11ShaderResourceView* noMaterial = nullptr;
    context->PSSetShaderResources(19, 1, &noMaterial);
    params = beforeGlass;
    UploadParameters();
}
} // namespace shader_test
