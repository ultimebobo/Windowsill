// Verify aperture generation and glass opacity classification using synthetic material maps.
#include "D3DTestSupport.h"
#include "windows/TextureAperture.h"
#include "windows/WindowAlignment.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
using Microsoft::WRL::ComPtr;
using test::CheckD3D;
using test::Require;
namespace
{
constexpr unsigned w = 64, h = 32;
class TextureMaskFixture final : public test::SoftwareDevice
{
  public:
    ComPtr<ID3D11ComputeShader> shader, atlasClassifier, stainedClassifier;
    // Create the WARP device and compile the shared detector.
    TextureMaskFixture()
    {
        ComPtr<ID3DBlob> code, errors;
        const auto compiled = ws::CompileTextureAperture(&code, &errors);
        if (FAILED(compiled) && errors)
        {
            std::cerr << static_cast<const char*>(errors->GetBufferPointer());
        }
        CheckD3D(compiled);
        CheckD3D(
            device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader));
        CheckD3D(ws::CompileTextureAperture(code.ReleaseAndGetAddressOf(), errors.ReleaseAndGetAddressOf(),
                                            "ClassifyAtlas"));
        CheckD3D(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                             &atlasClassifier));
        CheckD3D(ws::CompileTextureAperture(code.ReleaseAndGetAddressOf(), errors.ReleaseAndGetAddressOf(),
                                            "ClassifyStainedGlass"));
        CheckD3D(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                             &stainedClassifier));
    }
    // Read the production palette classifier's single cached GPU decision.
    bool IsStainedGlass(ID3D11ShaderResourceView* diffuse, bool srgb = false,
                        ID3D11ShaderResourceView* aperture = nullptr)
    {
        ComPtr<ID3D11ShaderResourceView> result;
        CheckD3D(ws::MakeStainedGlassMaterial(device.Get(), context.Get(), stainedClassifier.Get(),
                                              diffuse, srgb, aperture, &result));
        ComPtr<ID3D11Resource> resource;
        result->GetResource(&resource);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R32_UINT;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        CheckD3D(device->CreateTexture2D(&desc, nullptr, &staging));
        context->CopyResource(staging.Get(), resource.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        CheckD3D(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        const bool stained = *static_cast<const unsigned*>(mapped.pData) != 0;
        context->Unmap(staging.Get(), 0);
        return stained;
    }
    // Upload an authored RGBA texture for a synthetic material.
    ComPtr<ID3D11ShaderResourceView> MakeTexture(unsigned w, unsigned h,
                                                 const std::vector<std::uint32_t>& pixels, bool srgb = false)
    {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{pixels.data(), w * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        CheckD3D(device->CreateTexture2D(&d, &data, &texture));
        ComPtr<ID3D11ShaderResourceView> view;
        CheckD3D(device->CreateShaderResourceView(texture.Get(), nullptr, &view));
        return view;
    }
    // Run and read back the production detector on the supplied material.
    std::vector<std::uint8_t> GenerateMask(ID3D11ShaderResourceView* color,
                                           ID3D11ShaderResourceView* normal = nullptr, bool srgb = false,
                                           ID3D11ShaderResourceView* environmentMask = nullptr,
                                           ID3D11ShaderResourceView* glow = nullptr,
                                           ID3D11ShaderResourceView* materialMask = nullptr)
    {
        ComPtr<ID3D11ShaderResourceView> output;
        CheckD3D(ws::MakeTextureAperture(device.Get(), context.Get(), shader.Get(), color, normal, srgb,
                                         &output, atlasClassifier.Get(), environmentMask, glow,
                                         materialMask));
        return ReadMask(*output.Get());
    }

    // Copy a finished mask so the fixture can compare both execution paths byte for byte.
    std::vector<std::uint8_t> ReadMask(ID3D11ShaderResourceView& view)
    {
        ComPtr<ID3D11Resource> resource;
        view.GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        CheckD3D(resource.As(&texture));
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        CheckD3D(device->CreateTexture2D(&d, nullptr, &staging));
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        CheckD3D(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        std::vector<std::uint8_t> bytes(d.Width * d.Height);
        for (unsigned y = 0; y < d.Height; ++y)
        {
            std::memcpy(bytes.data() + y * d.Width,
                        static_cast<const char*>(mapped.pData) + y * mapped.RowPitch, d.Width);
        }
        context->Unmap(staging.Get(), 0);
        return bytes;
    }
};
// Keep neutral/tinted glass ordinary while recognizing artwork and ignoring masked colored trim.
void CheckStainedGlassClassification(TextureMaskFixture& fixture)
{
    for (const auto color : {0xff909090u, 0xff507090u, 0xff907050u, 0x00909090u})
    {
        auto uniform = fixture.MakeTexture(32, 32, std::vector<std::uint32_t>(32 * 32, color));
        Require(!fixture.IsStainedGlass(uniform.Get()), "Uniform glass was mistaken for stained artwork");
    }
    std::vector<std::uint32_t> pixels(32 * 32, 0xff909090);
    for (unsigned y = 0; y < 32; ++y)
    {
        for (unsigned x = 0; x < 32; ++x)
        {
            pixels[y * 32 + x] = x < 10 ? 0xff3030b0 : x < 22 ? 0xffb05030 : 0xff30a050;
        }
    }
    auto artwork = fixture.MakeTexture(32, 32, pixels);
    Require(fixture.IsStainedGlass(artwork.Get()), "Multicolored artwork did not receive stained-glass opacity");
    auto decoded = fixture.MakeTexture(32, 32, pixels, true);
    Require(fixture.IsStainedGlass(decoded.Get(), true), "sRGB decoding changed the artwork classification");
    auto fadedPixels = pixels;
    for (auto& pixel : fadedPixels)
    {
        const unsigned red = ((pixel & 255) + 5 * 128) / 6;
        const unsigned green = (((pixel >> 8) & 255) + 5 * 128) / 6;
        const unsigned blue = (((pixel >> 16) & 255) + 5 * 128) / 6;
        pixel = 0xff000000 | red | (green << 8) | (blue << 16);
    }
    auto faded = fixture.MakeTexture(32, 32, fadedPixels);
    Require(fixture.IsStainedGlass(faded.Get()), "Weathered artwork lost its stained-glass opacity");
    for (auto& pixel : pixels)
    {
        pixel &= 0x00ffffff;
    }
    auto specularAlpha = fixture.MakeTexture(32, 32, pixels);
    Require(fixture.IsStainedGlass(specularAlpha.Get()), "Material alpha hid stained-glass artwork");
    std::vector<std::uint32_t> mask(32 * 32, 0xffffffff);
    for (unsigned y = 0; y < 32; ++y)
    {
        for (unsigned x = 0; x < 32; ++x)
        {
            if (x >= 8 && x < 24)
            {
                pixels[y * 32 + x] = 0xff909090;
            }
            else
            {
                mask[y * 32 + x] = 0;
            }
        }
    }
    auto coloredTrim = fixture.MakeTexture(32, 32, pixels);
    auto aperture = fixture.MakeTexture(32, 32, mask);
    Require(!fixture.IsStainedGlass(coloredTrim.Get(), false, aperture.Get()),
            "Colored framing changed the opacity of ordinary glass inside the aperture");
    pixels.assign(32 * 32, 0xff909090);
    pixels[0] = 0xff3030b0;
    pixels[1] = 0xffb05030;
    auto stains = fixture.MakeTexture(32, 32, pixels);
    Require(!fixture.IsStainedGlass(stains.Get()), "Isolated stains changed the opacity of ordinary panes");
}
// Recognize low-saturation pigments without promoting neutral noise, shading, or tiny colored marks.
void CheckMutedStainedGlassClassification(TextureMaskFixture& fixture)
{
    constexpr unsigned size = 32;
    std::vector<std::uint32_t> pigments(size * size);
    std::vector<std::uint32_t> faintPigments(size * size);
    std::vector<std::uint32_t> noise(size * size);
    std::vector<std::uint32_t> brightNoise(size * size);
    std::vector<std::uint32_t> tinted(size * size);
    std::vector<std::uint32_t> sparse(size * size, 0xff606060);
    for (unsigned y = 0; y < size; ++y)
    {
        for (unsigned x = 0; x < size; ++x)
        {
            const unsigned index = y * size + x;
            pigments[index] = x < size / 2 ? 0xff60606a : 0xff6a6060;
            faintPigments[index] = x < size / 2 ? 0xff3c3c42 : 0xff423c3c;
            noise[index] = x < size / 2 ? 0xff202024 : 0xff242020;
            brightNoise[index] = x < size / 2 ? 0xffb4b4ba : 0xffbab4b4;
            const unsigned shade = 48 + (x + y) % 80;
            tinted[index] = 0xff000000 | shade | ((shade + 8) << 8) | ((shade + 16) << 16);
            if (x < 2)
            {
                sparse[index] = x == 0 ? 0xff60606a : 0xff6a6060;
            }
        }
    }
    for (bool srgb : {false, true})
    {
        auto artwork = fixture.MakeTexture(size, size, pigments, srgb);
        Require(fixture.IsStainedGlass(artwork.Get(), srgb),
                "Substantial muted pigments did not receive stained-glass opacity");
        auto faintArtwork = fixture.MakeTexture(size, size, faintPigments, srgb);
        Require(fixture.IsStainedGlass(faintArtwork.Get(), srgb),
                "Faint but distinct pigments did not receive stained-glass opacity");
        auto neutral = fixture.MakeTexture(size, size, noise, srgb);
        Require(!fixture.IsStainedGlass(neutral.Get(), srgb),
                "Near-neutral color noise was mistaken for stained artwork");
        auto brightNeutral = fixture.MakeTexture(size, size, brightNoise, srgb);
        Require(!fixture.IsStainedGlass(brightNeutral.Get(), srgb),
                "Low-saturation color noise was mistaken for stained artwork");
        auto shading = fixture.MakeTexture(size, size, tinted, srgb);
        Require(!fixture.IsStainedGlass(shading.Get(), srgb),
                "Shading in a single tinted pigment was mistaken for stained artwork");
        auto marks = fixture.MakeTexture(size, size, sparse, srgb);
        Require(!fixture.IsStainedGlass(marks.Get(), srgb),
                "Small muted marks changed the opacity of ordinary glass");
    }
}
// Verify glass, shutters, mullions, and sRGB handling.
void CheckGlassClassification(TextureMaskFixture& fixture)
{
    std::vector<std::uint32_t> pixels(w * h, 0xff080808);
    // Arbitrary layout: two glass islands, a wooden shutter, and a dark bar.
    for (unsigned y = 4; y < 28; ++y)
    {
        for (unsigned x = 4; x < 60; ++x)
        {
            pixels[y * w + x] = x < 24 ? 0x00404040 : x < 32 ? 0xff080808 : x < 48 ? 0xffb0b0b0 : 0xff204080;
        }
    }
    auto color = fixture.MakeTexture(w, h, pixels);
    auto detected = fixture.GenerateMask(color.Get());
    Require(detected[16 * w + 12] > 250, "Dark glass with zero material alpha was not opened");
    Require(detected[16 * w + 40] > 250, "Bright glass was not opened");
    Require(detected[16 * w + 28] < 5 && detected[0] < 5, "Leading or atlas gutters were opened");
    Require(detected[16 * w + 55] < 5, "Warm wooden shutter was opened");
    auto srgbColor = fixture.MakeTexture(w, h, pixels, true);
    auto decoded = fixture.GenerateMask(srgbColor.Get(), nullptr, true);
    Require(decoded == detected, "sRGB view changed authored glass classification");
}

// Verify detection follows moved glass in replacement pixels.
void CheckTextureReplacer(TextureMaskFixture& fixture)
{
    std::vector<std::uint32_t> pixels(w * h);
    // A replacer moves the glass to a formerly opaque atlas region.
    std::fill(pixels.begin(), pixels.end(), 0xff080808);
    for (unsigned y = 8; y < 24; ++y)
    {
        for (unsigned x = 25; x < 39; ++x)
        {
            pixels[y * w + x] = 0xff606060;
        }
    }
    auto replaced = fixture.MakeTexture(w, h, pixels);
    auto moved = fixture.GenerateMask(replaced.Get());
    Require(moved[16 * w + 32] > 250 && moved[16 * w + 12] < 5,
            "Mask still depends on the old atlas coordinates");
}

// Verify pane detail stays continuous while thin leading remains opaque.
void CheckMottledGlass(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 128, height = 96;
    std::vector<std::uint32_t> pixels(width * height, 0xff080808);
    std::vector<std::uint32_t> normals(width * height, 0xffff8080);
    unsigned noise = 17;
    for (unsigned y = 8; y < height - 8; ++y)
    {
        for (unsigned x = 8; x < width - 8; ++x)
        {
            noise = noise * 1664525 + 1013904223;
            const unsigned gray = 80 + (noise >> 24) % 120;
            // Brightness, slight color variation, material alpha and normal
            // grain all belong to the glass surface, not its aperture shape.
            pixels[y * width + x] =
                (noise & 0xff000000) | (gray << 16) | ((gray + (noise >> 16) % 12) << 8) | gray;
            normals[y * width + x] =
                0xffff0000 | ((72 + (noise >> 8) % 112) << 8) | (72 + (noise >> 16) % 112);
            if (x % 19 == 0 && y % 11 == 0)
            {
                pixels[y * width + x] = 0xff6090b0;
            }
            // Isolated dark stains, including a small patch, must not remain
            // opaque inside a continuous pane.
            if ((x % 17 == 0 && y % 13 == 0) || (x >= 35 && x <= 37 && y >= 35 && y <= 37))
            {
                pixels[y * width + x] = 0xff080808;
                normals[y * width + x] = 0xff8080ff;
            }
        }
    }
    // A one-pixel vertical bar and diagonal lead must survive the denoising.
    for (unsigned y = 8; y < height - 8; ++y)
    {
        pixels[y * width + 64] = 0xff080808;
        pixels[y * width + y + 20] = 0xff080808;
    }
    auto color = fixture.MakeTexture(width, height, pixels);
    auto normal = fixture.MakeTexture(width, height, normals);
    for (auto* n : {static_cast<ID3D11ShaderResourceView*>(nullptr), normal.Get()})
    {
        const auto mask = fixture.GenerateMask(color.Get(), n);
        Require(std::all_of(mask.begin(), mask.end(), [](auto value) { return value == 0 || value == 255; }),
                "Automatic aperture retained fractional gray coverage");
        for (unsigned y = 16; y < height - 16; ++y)
        {
            for (unsigned x = 16; x < width - 16; ++x)
            {
                if (std::abs(int(x) - 64) > 5 && std::abs(int(x) - int(y) - 20) > 6)
                {
                    Require(mask[y * width + x] == 255,
                            ("Texture variation left opaque or gray flecks in glass at " + std::to_string(x) +
                             "," + std::to_string(y) + (n ? " with normals" : " without normals"))
                                .c_str());
                }
            }
            Require(mask[y * width + 64] == 0 && mask[y * width + y + 20] == 0,
                    "Glass denoising erased thin vertical or diagonal leading");
        }
        Require(mask[0] == 0, "Glass denoising opened the surrounding frame");
    }
}

// Verify opposing bevels retain raised and grooved bars.
void CheckRaisedBars(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 128, height = 96;
    for (const int orientation : {0, 1, -1})
    {
        for (const bool grooved : {false, true})
        {
            std::vector<std::uint32_t> pixels(width * height, 0xff606060);
            std::vector<std::uint32_t> normals(width * height, 0xffff8080);
            const float axisScale = orientation ? .70710678f : 1.f;
            for (unsigned y = 0; y < height; ++y)
            {
                const int center = orientation ? 64 + orientation * (int(y) - 48) : 64;
                for (unsigned x = 0; x < width; ++x)
                {
                    const int distance = int(x) - center;
                    if (std::abs(distance) <= 5)
                    {
                        pixels[y * width + x] = grooved ? 0xff406080 : 0xffb0b0b0;
                        if (std::abs(distance) >= 3)
                        {
                            const float slope = (distance < 0 ? -.8f : .8f) * axisScale * (grooved ? -1 : 1);
                            const unsigned nx = unsigned((1 + slope) * 127.5f);
                            const unsigned ny = unsigned((1 + slope * orientation) * 127.5f);
                            normals[y * width + x] = 0xffff0000 | (ny << 8) | nx;
                        }
                    }
                }
            }
            auto color = fixture.MakeTexture(width, height, pixels);
            auto normal = fixture.MakeTexture(width, height, normals);
            const auto mask = fixture.GenerateMask(color.Get(), normal.Get());
            for (unsigned y = 20; y < height - 20; ++y)
            {
                const int center = orientation ? 64 + orientation * (int(y) - 48) : 64;
                for (int offset = -2; offset <= 2; ++offset)
                {
                    Require(mask[y * width + center + offset] == 0,
                            "Flat bright metal between raised bevels became transparent");
                }
                Require(mask[y * width + center - 14] == 255 && mask[y * width + center + 14] == 255,
                        "Raised-bar protection closed the adjacent glass");
            }
        }
    }
    // Two narrow metal strips surround a five-pixel pane. Their near slopes
    // face into the glass; the detector must not search past those boundaries.
    std::vector<std::uint32_t> pixels(width * height, 0xff606060);
    std::vector<std::uint32_t> normals(width * height, 0xffff8080);
    for (unsigned y = 0; y < height; ++y)
    {
        for (const int center : {64, 80})
        {
            for (int offset = -5; offset <= 5; ++offset)
            {
                pixels[y * width + center + offset] = 0xffb0b0b0;
                if (std::abs(offset) >= 3)
                {
                    normals[y * width + center + offset] = offset < 0 ? 0xffff8019 : 0xffff80e5;
                }
            }
        }
    }
    auto color = fixture.MakeTexture(width, height, pixels);
    auto normal = fixture.MakeTexture(width, height, normals);
    const auto mask = fixture.GenerateMask(color.Get(), normal.Get());
    Require(mask[48 * width + 72] == 255, "Raised-bar protection bridged a narrow recessed pane");
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const bool metal = (x >= 59 && x <= 69) || (x >= 75 && x <= 85);
            pixels[y * width + x] = metal ? 0xff406080 : 0xffb06030;
        }
    }
    auto colored = fixture.MakeTexture(width, height, pixels);
    Require(fixture.GenerateMask(colored.Get(), normal.Get())[48 * width + 72] == 255,
            "Grooved-strip protection closed colored glass with a different edge material");
}

// Verify weathered wood and isolated pale knots remain opaque.
void CheckWeatheredWood(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 128;
    std::vector<std::uint32_t> pixels(width * height), normals(width * height, 0xffff8080);
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const unsigned shade = 80 + (x * 31 + y * 17) % 100;
            // Pale, low-saturation grain with a flat authored normal map used
            // to qualify as neutral glass. Material alpha varies independently.
            pixels[y * width + x] =
                x < 64    ? ((x + y) % 256 << 24) | shade | ((shade - 2) << 8) | ((shade - 14) << 16)
                : x < 128 ? 0xff000000 | shade * 0x010101
                          : 0xff406099;
            if (x >= 30 && x <= 31 && y >= 50 && y <= 51)
            {
                pixels[y * width + x] = 0xffa0a0a0;
            }
        }
    }
    for (const bool mirrored : {false, true})
    {
        if (mirrored)
        {
            for (unsigned y = 0; y < height; ++y)
            {
                std::reverse(pixels.begin() + y * width, pixels.begin() + (y + 1) * width);
            }
        }
        auto source = fixture.MakeTexture(width, height, pixels);
        auto normal = fixture.MakeTexture(width, height, normals);
        for (auto* n : {static_cast<ID3D11ShaderResourceView*>(nullptr), normal.Get()})
        {
            const auto mask = fixture.GenerateMask(source.Get(), n);
            const auto at = [&](unsigned x, unsigned y)
            { return mask[y * width + (mirrored ? width - 1 - x : x)]; };
            for (unsigned y = 8; y < height - 8; ++y)
            {
                for (unsigned x = 8; x < 56; ++x)
                {
                    Require(at(x, y) == 0, "Weathered wood or a pale knot became transparent");
                    Require(at(x + 64, y) == 255, "Wood rejection closed mottled neutral glass");
                    if (n)
                    {
                        Require(at(x + 128, y) == 255, "Wood rejection closed smooth warm stained glass");
                    }
                }
            }
            // Opaque pieces precede real panes in a combined mesh. They must
            // not consume the surface cap and leave later windows unchanged.
            std::vector<ws::Vec3> vertices;
            std::vector<ws::UVPoint> uv;
            std::vector<std::uint16_t> indices;
            for (unsigned piece = 0; piece < 262; ++piece)
            {
                const auto first = static_cast<std::uint16_t>(vertices.size());
                const float left = piece * 32.f;
                vertices.insert(vertices.end(),
                                {{left, 0, 0}, {left + 16, 0, 0}, {left + 16, 0, 64}, {left, 0, 64}});
                const float u = piece < 260 ? 16.f / width : 80.f / width;
                const auto mapU = [&](float s) { return mirrored ? 1 - s : s; };
                uv.insert(uv.end(), {{mapU(u), .25f},
                                     {mapU(u + 16.f / width), .25f},
                                     {mapU(u + 16.f / width), .75f},
                                     {mapU(u), .75f}});
                for (const unsigned index : {0, 1, 2, 0, 2, 3})
                {
                    indices.push_back(first + index);
                }
            }
            const auto glass = ws::WindowGlassTriangles(
                uv, indices, [&](float u, float v)
                { return mask[unsigned(v * height) * width + unsigned(u * width)] >= 128; });
            const auto surfaces = ws::SplitWindowSurfaces(
                vertices, indices, std::vector<ws::IndexRange>{{0, unsigned(indices.size())}}, glass);
            Require(surfaces.size() == 2 && surfaces[0].center.x > 260 * 32,
                    "Opaque atlas geometry exhausted the surface cap before the actual panes");
        }
    }
}

// Verify consistent shallow normal slopes preserve framing.
void CheckShallowBevels(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 128, height = 96;
    std::vector<std::uint32_t> pixels(width * height, 0xff909090), normals(width * height, 0xffff8080);
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 48; x < 80; ++x)
        {
            // A broad shallow bevel has less slope than the old 0.55 cutoff.
            normals[y * width + x] = x < 64 ? 0xffff8049 : 0xffff80b6;
        }
    }
    auto color = fixture.MakeTexture(width, height, pixels);
    auto normal = fixture.MakeTexture(width, height, normals);
    const auto mask = fixture.GenerateMask(color.Get(), normal.Get());
    for (unsigned y = 8; y < height - 8; ++y)
    {
        for (unsigned x = 52; x < 60; ++x)
        {
            Require(mask[y * width + x] == 0 && mask[y * width + x + 16] == 0,
                    "Sustained shallow frame bevel became transparent");
        }
        Require(mask[y * width + 24] == 255 && mask[y * width + 104] == 255,
                "Shallow bevel protection closed neighboring glass");
    }
}

// Verify bounded connectivity rejects isolated clear flecks.
void CheckIsolatedClearPatches(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 128;
    std::vector<std::uint32_t> pixels(width * height, 0xff080808);
    const auto clear = [&](unsigned left, unsigned top, unsigned columns, unsigned rows)
    {
        for (unsigned y = top; y < top + rows; ++y)
        {
            for (unsigned x = left; x < left + columns; ++x)
            {
                pixels[y * width + x] = 0xffb0b0b0;
            }
        }
    };
    // Flat bright highlights at opaque bar junctions used to become little
    // clear islands. Check every pixel, including the cleanup size boundary.
    for (const auto patch :
         {std::array{12u, 1u}, std::array{32u, 2u}, std::array{56u, 4u}, std::array{80u, 8u}})
    {
        clear(patch[0], 16, patch[1], patch[1]);
    }
    clear(112, 16, 13, 5); // 65 connected pixels must remain clear.
    clear(160, 16, 1, 80); // Thin openings survive; this is not an erosion filter.
    clear(0, 60, 1, 1);    // A texture-border fleck is still an isolated artifact.
    clear(12, 72, 40, 1);
    clear(51, 73, 1, 1);
    clear(12, 74, 40, 1); // A winding opening must be measured by connectivity.
    auto color = fixture.MakeTexture(width, height, pixels);
    auto normal = fixture.MakeTexture(width, height, std::vector<std::uint32_t>(width * height, 0xffff8080));
    for (auto* n : {static_cast<ID3D11ShaderResourceView*>(nullptr), normal.Get()})
    {
        const auto mask = fixture.GenerateMask(color.Get(), n);
        for (const auto patch :
             {std::array{12u, 1u}, std::array{32u, 2u}, std::array{56u, 4u}, std::array{80u, 8u}})
        {
            for (unsigned y = 16; y < 16 + patch[1]; ++y)
            {
                for (unsigned x = patch[0]; x < patch[0] + patch[1]; ++x)
                {
                    Require(mask[y * width + x] == 0, "Automatic aperture left an isolated hole in metal");
                }
            }
        }
        for (unsigned y = 16; y < 21; ++y)
        {
            for (unsigned x = 112; x < 125; ++x)
            {
                Require(mask[y * width + x] == 255,
                        "Cleanup inconsistently removed part of a connected opening");
            }
        }
        for (unsigned y = 16; y < 96; ++y)
        {
            Require(mask[y * width + 160] == 255, "Cleanup closed a narrow connected opening");
        }
        Require(mask[60 * width] == 0, "Cleanup retained an isolated texture-border pixel");
        for (unsigned x = 12; x < 52; ++x)
        {
            Require(mask[72 * width + x] == 255 && mask[74 * width + x] == 255,
                    "Cleanup closed part of a winding connected opening");
        }
        Require(mask[73 * width + 51] == 255, "Cleanup disconnected a winding opening");
    }
}

// Verify repeated and shaded atlas mattes remain opaque.
void CheckAtlasPadding(TextureMaskFixture& fixture)
{
    std::vector<std::uint32_t> pixels(w * h);
    // Repeated nonblack padding must not be mistaken for neutral glass.
    std::fill(pixels.begin(), pixels.end(), 0xff969696);
    for (unsigned y = 4; y < 28; ++y)
    {
        for (unsigned x = 4; x < 60; ++x)
        {
            pixels[y * w + x] = 0xff505050;
        }
    }
    auto padded = fixture.MakeTexture(w, h, pixels);
    auto padding = fixture.GenerateMask(padded.Get());
    Require(padding[0] == 0 && padding[16 * w + 3] == 0 && padding[16 * w + 4] == 255 &&
                padding[16 * w + 16] == 255,
            "Flat atlas padding was not separated from glass at its boundary");
    // A baked shadow in the matte must stay opaque even when its normal is flat.
    for (unsigned y = 8; y < 24; ++y)
    {
        for (unsigned x = 0; x < 4; ++x)
        {
            pixels[y * w + x] = 0xff8e8e8e;
        }
    }
    auto shadowed = fixture.MakeTexture(w, h, pixels);
    auto flat = fixture.MakeTexture(w, h, std::vector<std::uint32_t>(w * h, 0xffff8080));
    const auto shadowMask = fixture.GenerateMask(shadowed.Get(), flat.Get());
    Require(shadowMask[16 * w] == 0 && shadowMask[16 * w + 16] == 255,
            "Shaded atlas matte became glass or closed the adjacent pane");
}

// Verify a uniform glass-only texture remains eligible.
void CheckSinglePixelGlass(TextureMaskFixture& fixture)
{
    // A uniform, glass-only material is valid, including non-square tiny maps.
    auto plain = fixture.MakeTexture(1, 1, {0xff505050});
    Require(fixture.GenerateMask(plain.Get())[0] > 250,
            "Uniform glass-only material was rejected as padding");
}

// Verify normals protect bevels and identify tinted glass.
void CheckNormalEvidence(TextureMaskFixture& fixture)
{
    std::vector<std::uint32_t> pixels(w * h);
    // Normal-map evidence preserves a bevel even when its diffuse is gray.
    std::vector<std::uint32_t> normals(w * h, 0xffff8080);
    for (unsigned y = 0; y < h; ++y)
    {
        for (unsigned x = 24; x < 40; ++x)
        {
            normals[y * w + x] = 0xff8080ff;
        }
    }
    auto normal = fixture.MakeTexture(w, h, normals);
    std::fill(pixels.begin(), pixels.end(), 0xff606060);
    auto gray = fixture.MakeTexture(w, h, pixels);
    auto beveled = fixture.GenerateMask(gray.Get(), normal.Get());
    Require(beveled[16 * w + 12] > 250 && beveled[16 * w + 32] < 5,
            "Normal-map bevel did not protect a neutral frame");
    auto stained = fixture.MakeTexture(1, 1, {0xff3050b0}), flat = fixture.MakeTexture(1, 1, {0xffff8080});
    Require(fixture.GenerateMask(stained.Get(), flat.Get())[0] > 250, "Smooth colored glass was not opened");
    Require(fixture.GenerateMask(stained.Get())[0] < 5,
            "Uncertain colored material without normals was treated as glass");
    // Spatial averaging must not turn a rough colored frame into stained glass.
    std::fill(pixels.begin(), pixels.end(), 0xff3050b0);
    for (unsigned y = 0; y < h; ++y)
    {
        for (unsigned x = 0; x < w; ++x)
        {
            normals[y * w + x] = (x + y) % 2 ? 0xffff00ff : 0xffffff00;
        }
    }
    auto roughColor = fixture.MakeTexture(w, h, pixels);
    auto roughNormal = fixture.MakeTexture(w, h, normals);
    Require(fixture.GenerateMask(roughColor.Get(), roughNormal.Get())[16 * w + 32] == 0,
            "Glass denoising opened a rough colored frame");
}

// Verify muted and frosted colors remain continuous across sRGB views.
void CheckMutedTintedGlass(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 96;
    // Muted blue, cyan, yellow and warm white straddle the old chroma gap.
    // Vary brightness and alpha independently, with fine frosted normal detail.
    for (const auto tint : {std::array{76u, 96u, 104u}, std::array{78u, 104u, 96u},
                            std::array{132u, 134u, 110u}, std::array{150u, 146u, 130u}})
    {
        std::vector<std::uint32_t> pixels(width * height), normals(width * height);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const unsigned shade = (x * 31 + y * 17) % 40;
                pixels[y * width + x] = ((x + y) % 256 << 24) | (tint[0] + shade) | ((tint[1] + shade) << 8) |
                                        ((tint[2] + shade) << 16);
                normals[y * width + x] =
                    0xffff0000 | ((116 + (x * 7 + y * 13) % 24) << 8) | (116 + (x * 11 + y * 3) % 24);
            }
        }
        auto normal = fixture.MakeTexture(width, height, normals);
        for (const bool srgb : {false, true})
        {
            auto color = fixture.MakeTexture(width, height, pixels, srgb);
            const auto mask = fixture.GenerateMask(color.Get(), normal.Get(), srgb);
            Require(std::all_of(mask.begin(), mask.end(), [](auto value) { return value == 255; }),
                    "Muted blue or frosted yellow glass remained opaque or speckled");
        }
    }
}

// Verify contextual contrast protects broad opaque framing.
void CheckBroadDarkFrames(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 256, height = 192;
    for (const bool horizontal : {false, true})
    {
        std::vector<std::uint32_t> pixels(width * height), normals(width * height, 0xffff8080);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const unsigned axis = horizontal ? y : x;
                // A 64-texel flat metal center is wider than the bevel search.
                const bool metal = axis >= 64 && axis < 128;
                const unsigned gray = 20 + (x * 7 + y * 11) % 12;
                pixels[y * width + x] = metal ? 0xff000000 | gray * 0x010101 : 0xff68604c;
                if (x < 8 || y < 8 || x >= width - 8 || y >= height - 8)
                {
                    pixels[y * width + x] = 0xff080808;
                }
            }
        }
        auto normal = fixture.MakeTexture(width, height, normals);
        auto color = fixture.MakeTexture(width, height, pixels);
        const auto mask = fixture.GenerateMask(color.Get(), normal.Get());
        for (unsigned y = 16; y < height - 16; ++y)
        {
            for (unsigned x = 16; x < width - 16; ++x)
            {
                const unsigned axis = horizontal ? y : x;
                if (axis >= 72 && axis < 120)
                {
                    Require(mask[y * width + x] == 0, "Broad flat dark metal became transparent");
                }
                if (axis < 48 || axis >= 144)
                {
                    Require(mask[y * width + x] == 255, "Broad-frame rejection closed adjacent blue glass");
                }
            }
        }
    }
    // Contrast needs surrounding evidence. Uniform dark glass stays eligible,
    // and an ordinary shadow within the same tinted material is not a frame.
    auto dark = fixture.MakeTexture(1, 1, {0xff181818});
    Require(fixture.GenerateMask(dark.Get())[0] == 255, "Broad-frame rejection closed uniform dark glass");
    std::vector<std::uint32_t> pixels(width * height);
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            pixels[y * width + x] = x < 128 ? 0xff605840 : 0xffc0b080;
        }
    }
    auto shadowed = fixture.MakeTexture(width, height, pixels);
    auto normal = fixture.MakeTexture(width, height, std::vector<std::uint32_t>(width * height, 0xffff8080));
    const auto mask = fixture.GenerateMask(shadowed.Get(), normal.Get());
    Require(mask[96 * width + 64] == 255, "Distant contrast closed a shaded pane of the same pigment");
}

// Distinguish directional wood grain from warm glass frosting.
void CheckDirectionalWarmGrain(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 128, height = 96;
    for (const bool vertical : {false, true})
    {
        std::vector<std::uint32_t> pixels(width * height), normals(width * height);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const unsigned shade = 80 + (x * 31 + y * 17) % 100;
                pixels[y * width + x] = 0xff000000 | shade | ((shade - 2) << 8) | ((shade - 14) << 16);
                // Equal normal variance is not equal material evidence: the
                // wood's variation follows a strip, while frosting varies in XY.
                const unsigned slope = ((vertical ? x : y) / 4) % 2 ? 144 : 108;
                normals[y * width + x] =
                    x < 64
                        ? 0xffff0000 | (vertical ? 0x8000 | slope : (slope << 8) | 0x80)
                        : 0xffff0000 | ((116 + (x * 7 + y * 13) % 24) << 8) | (116 + (x * 11 + y * 3) % 24);
            }
        }
        auto color = fixture.MakeTexture(width, height, pixels);
        auto normal = fixture.MakeTexture(width, height, normals);
        const auto mask = fixture.GenerateMask(color.Get(), normal.Get());
        for (unsigned y = 8; y < height - 8; ++y)
        {
            for (unsigned x = 8; x < 56; ++x)
            {
                Require(mask[y * width + x] == 0, "Directional wooden grain was mistaken for frosting");
                Require(mask[y * width + x + 64] == 255, "Isotropic warm frosting was mistaken for wood");
            }
        }
    }
}

// Verify an aligned companion opens shaded panes and keeps wood and leading opaque.
void CheckEnvironmentMask(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 256, height = 128;
    std::vector<std::uint32_t> diffuse(width * height, 0xff686868);
    std::vector<std::uint32_t> environmentMask(width * height, 0xff000000);
    // Two reflective panes on a bright shutter surround with zero reflection.
    for (unsigned y = 16; y < 112; ++y)
    {
        for (unsigned x = 56; x < 200; ++x)
        {
            const unsigned index = y * width + x;
            const bool frame = x < 60 || x >= 196 || y < 20 || y >= 108 || (x >= 127 && x < 130);
            diffuse[index] = frame ? 0xff030303 : 0xff12181e;
            if (!frame)
            {
                const unsigned brightness = 10 + (y - 20);
                environmentMask[index] |= brightness << 16 | brightness << 8 | brightness;
            }
        }
    }
    environmentMask[64 * width + 80] = 0xff000000; // An enclosed dark pane fleck.
    environmentMask[50 * width + 38] = 0xff141414; // An isolated mark on wood.
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto hint = fixture.MakeTexture(width, height, environmentMask);
    auto srgbColor = fixture.MakeTexture(width, height, diffuse, true);
    const auto detected = fixture.GenerateMask(color.Get(), nullptr, false, hint.Get());
    Require(detected == fixture.GenerateMask(srgbColor.Get(), nullptr, true, hint.Get()),
            "sRGB decoding changed companion validation");
    Require(detected[25 * width + 80] == 255 && detected[64 * width + 80] == 255 &&
                detected[100 * width + 160] == 255,
            "Shading or a small blemish interrupted glass coverage");
    Require(detected[64 * width + 128] == 0 && detected[64 * width + 57] == 0 &&
                detected[64 * width + 32] == 0 && detected[50 * width + 38] == 0,
            "The environment mask opened leading, framing, or wood");

    // Feed the detected mask through the placement pipeline with a glass quad and a wood quad.
    const std::vector<ws::Vec3> positions{{0, 0, 0},  {16, 0, 0}, {16, 0, 32}, {0, 0, 32},
                                          {32, 0, 0}, {48, 0, 0}, {48, 0, 32}, {32, 0, 32}};
    const std::vector<ws::UVPoint> uv{{.30f, .25f}, {.42f, .25f}, {.42f, .75f}, {.30f, .75f},
                                      {.04f, .25f}, {.16f, .25f}, {.16f, .75f}, {.04f, .75f}};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    const auto glass = ws::WindowGlassTriangles(
        uv, indices, [&](float u, float v)
        { return detected[unsigned(v * height) * width + unsigned(u * width)] >= 128; });
    const auto surfaces = ws::SplitWindowSurfaces(
        positions, indices, std::vector<ws::IndexRange>{{0, unsigned(indices.size())}}, glass);
    Require(surfaces.size() == 1 && surfaces.front().center.x < 16,
            "Placement should see the glass quad and ignore the wood quad");

    // A texture replacer can leave behind a companion from a different layout.
    std::vector<std::uint32_t> shifted(environmentMask.size());
    for (unsigned y = 0; y < height; ++y)
    {
        auto row = environmentMask.begin() + y * width;
        std::rotate_copy(row, row + width / 4, row + width, shifted.begin() + y * width);
    }
    auto stale = fixture.MakeTexture(width, height, shifted);
    auto uninformative =
        fixture.MakeTexture(width, height, std::vector<std::uint32_t>(width * height, 0xff808080));
    const auto fallback = fixture.GenerateMask(color.Get());
    Require(detected != fallback &&
                fallback == fixture.GenerateMask(color.Get(), nullptr, false, stale.Get()) &&
                fallback == fixture.GenerateMask(color.Get(), nullptr, false, uninformative.Get()),
            "A misplaced or uniform companion changed the fallback detector");
}

// Verify that aligned glow preserves glass and rejects warm shutter highlights.
void CheckAlignedGlow(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 256, height = 192;
    std::vector<std::uint32_t> diffuse(width * height, 0xff333333);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 17; y < 171; ++y)
    {
        for (unsigned x = 23; x < 229; ++x)
        {
            const auto index = y * width + x;
            if (x < 174)
            {
                const bool leading = (x >= 93 && x < 98) || (y >= 89 && y < 94);
                diffuse[index] = leading ? 0xff080808 : 0xff46544c;
                glow[index] = leading ? 0xff000000 : 0xff545454;
            }
            else if (x >= 192)
            {
                const bool slatHighlight = y % 17 <= 1;
                diffuse[index] = slatHighlight ? 0xff364a5f : 0xff1f2d3b;
                glow[index] = slatHighlight ? 0xff383838 : 0xff000000;
            }
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto srgb = fixture.MakeTexture(width, height, diffuse, true);
    auto emission = fixture.MakeTexture(width, height, glow);
    auto detected = fixture.GenerateMask(color.Get(), nullptr, false, nullptr, emission.Get());
    Require(detected == fixture.GenerateMask(srgb.Get(), nullptr, true, nullptr, emission.Get()),
            "sRGB decoding changed emissive alignment");
    Require(detected[60 * width + 58] == 255 && detected[120 * width + 145] == 255 &&
                detected[89 * width + 120] == 0 && detected[60 * width + 95] == 0 &&
                detected[12 * width + 120] == 0 && detected[51 * width + 208] == 0,
            "Aligned glow should open glass without opening leading, padding, or shutter slats");
    auto uniform = fixture.MakeTexture(width, height, std::vector<std::uint32_t>(width * height, 0xff404040));
    std::rotate(glow.begin(), glow.begin() + 47 * width, glow.end());
    auto shifted = fixture.MakeTexture(width, height, glow);
    const auto fallback = fixture.GenerateMask(color.Get());
    Require(fallback == fixture.GenerateMask(color.Get(), nullptr, false, nullptr, uniform.Get()) &&
                fallback == fixture.GenerateMask(color.Get(), nullptr, false, nullptr, shifted.Get()),
            "An uninformative or displaced glow map changed the fallback detector");
}

// Open warm-colored stained glass under aligned or stale glow, while rejecting narrow shutter highlights.
void CheckColoredEmissiveGlass(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 128;
    for (bool stale : {false, true})
    {
        std::vector<std::uint32_t> diffuse(width * height, 0xff202020);
        std::vector<std::uint32_t> normals(width * height, 0xffff8080);
        std::vector<std::uint32_t> glow(width * height, 0xff000000);
        for (unsigned y = 16; y < 112; ++y)
        {
            for (unsigned x = 20; x < 180; ++x)
            {
                const auto index = y * width + x;
                if (x < 140)
                {
                    const bool leading = x >= 80 && x < 84;
                    diffuse[index] = leading ? 0xff080808 : 0xff525578;
                    if (!leading)
                    {
                        normals[index] = 0xffff0000 | ((y % 2 ? 104u : 152u) << 8) |
                                         (x % 2 ? 96u : 160u);
                    }
                    const bool lit = stale ? y < 56 || y >= 75 : !leading;
                    glow[index] = lit ? 0xff777777 : 0xff000000;
                }
                else if (x >= 160)
                {
                    const bool highlight = y % 17 <= 1;
                    diffuse[index] = highlight ? 0xff364a5f : 0xff1f2d3b;
                    glow[index] = highlight ? 0xff383838 : 0xff000000;
                }
            }
        }
        auto color = fixture.MakeTexture(width, height, diffuse);
        auto normal = fixture.MakeTexture(width, height, normals);
        auto emission = fixture.MakeTexture(width, height, glow);
        const auto mask = fixture.GenerateMask(color.Get(), normal.Get(), false, nullptr, emission.Get());
        Require(mask[32 * width + 46] == 255 && mask[64 * width + 46] == 255 &&
                    mask[96 * width + 115] == 255,
                ("Corroborated emission rejected red glass; stale=" + std::to_string(stale) + ": " +
                 std::to_string(mask[32 * width + 46]) + ", " + std::to_string(mask[64 * width + 46]) +
                 ", " + std::to_string(mask[96 * width + 115])).c_str());
        Require(mask[32 * width + 82] == 0 && mask[64 * width + 82] == 0 && mask[51 * width + 168] == 0,
                "Colored-glass support opened leading or a narrow warm shutter highlight");
        if (!stale)
        {
            const auto withoutNormal = fixture.GenerateMask(color.Get(), nullptr, false, nullptr, emission.Get());
            Require(withoutNormal[64 * width + 46] == 255 && withoutNormal[51 * width + 168] == 0,
                    "Aligned red glass requires a normal map or opens a shutter highlight");
        }
    }
}

// Separate neutral mottled panes from dark framing without copying a feathered glow halo.
void CheckNeutralEmissiveFrames(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 128;
    std::vector<std::uint32_t> diffuse(width * height, 0xff101010);
    std::vector<std::uint32_t> normals(width * height, 0xffff8080);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 16; y < 112; ++y)
    {
        for (unsigned x = 20; x < 172; ++x)
        {
            const auto index = y * width + x;
            const bool frame = (x >= 80 && x < 89) || y == 62;
            const bool shaded = y >= 88 && y < 104 && x >= 40 && x < 120;
            unsigned gray = frame ? 12 : shaded ? 40 : 56 + (x * 17 + y * 13) % 32;
            if (x >= 44 && x < 46 && y >= 42 && y < 44)
            {
                gray = 20;
            }
            diffuse[index] = 0xff000000 | gray * 0x010101;
            normals[index] = 0xffff0000 | ((y % 2 ? 116u : 140u) << 8) | (x % 2 ? 116u : 140u);
            const int distance = std::min({int(x) - 20, 171 - int(x), int(y) - 16, 111 - int(y)});
            const auto emission = unsigned(std::clamp((distance + 2) * 4, 0, 160));
            glow[index] = 0xff000000 | emission * 0x010101;
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto normal = fixture.MakeTexture(width, height, normals);
    auto emission = fixture.MakeTexture(width, height, glow);
    const auto mask = fixture.GenerateMask(color.Get(), normal.Get(), false, nullptr, emission.Get());
    Require(mask[48 * width + 84] == 0 && mask[62 * width + 54] == 0 && mask[8 * width + 54] == 0,
            "Neutral pane detection opened broad framing, thin leading, or the atlas matte");
    Require(mask[48 * width + 54] == 255 && mask[96 * width + 54] == 255 && mask[42 * width + 44] == 255,
            "Neutral framing protection lost shaded glass or retained a small mottling hole");
}

// Verify a broadly aligned glow map can guide detection without stamping its fine pattern onto the glass.
void CheckTexturedGlow(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 256, height = 192;
    std::vector<std::uint32_t> diffuse(width * height, 0xff333333);
    std::vector<std::uint32_t> normals(width * height, 0xffff8080);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 24; y < 164; ++y)
    {
        for (unsigned x = 28; x < 216; ++x)
        {
            const auto index = y * width + x;
            const bool leading = x >= 112 && x < 117;
            diffuse[index] = leading ? 0xff040404 : 0xff30332f;
            if (!leading)
            {
                const unsigned normalX = (x + y / 5) % 2 ? 96 : 160;
                const unsigned normalY = (x / 5 + y) % 2 ? 104 : 152;
                normals[index] = 0xffff0000 | (normalY << 8) | normalX;
            }
            const bool staleDetail = y >= 77 && y < 105;
            glow[index] = staleDetail ? 0xff000000 : 0xff777777;
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto normal = fixture.MakeTexture(width, height, normals);
    auto emission = fixture.MakeTexture(width, height, glow);
    const auto detected = fixture.GenerateMask(color.Get(), normal.Get(), false, nullptr, emission.Get());
    Require(detected[90 * width + 60] == 255 && detected[90 * width + 168] == 255,
            "A stale emissive pattern cut through textured glass");
    Require(detected[52 * width + 114] == 0 && detected[10 * width + 60] == 0,
            "Broad emissive support opened the lead or atlas padding");
    const auto fallback = fixture.GenerateMask(color.Get(), normal.Get());
    Require(detected != fallback, "The detector did not use corroborated glow evidence");
}

// Extend a feathered glow marker to shaded glass while stopping at relief boundaries.
void CheckFeatheredGlowMargins(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 128;
    for (unsigned shift : {0u, 5u})
    {
        const unsigned left = 28 + shift, right = 156 + shift, top = 20, bottom = 108;
        std::vector<std::uint32_t> diffuse(width * height, 0xff404040);
        std::vector<std::uint32_t> normals(width * height, 0xffff8080);
        std::vector<std::uint32_t> glow(width * height, 0xff000000);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const auto index = y * width + x;
                const int distance = std::min({int(x) - int(left), int(right) - 1 - int(x), int(y) - int(top),
                                               int(bottom) - 1 - int(y)});
                const unsigned emission = unsigned(std::clamp((distance + 2) * 5, 0, 160));
                glow[index] = 0xff000000 | emission | (emission << 8) | (emission << 16);
                if (x >= left && x < right && y >= top && y < bottom)
                {
                    diffuse[index] = 0xff606c64;
                    const unsigned normalX = x % 2 ? 116 : 140;
                    const unsigned normalY = y % 2 ? 116 : 140;
                    normals[index] = 0xffff0000 | (normalY << 8) | normalX;
                }
                // Raised frame edges are outside the recessed pane.
                if (y >= top && y < bottom && (x == left - 2 || x == left - 1))
                {
                    normals[index] = 0xffff80e0;
                }
                if (y >= top && y < bottom && (x == right || x == right + 1))
                {
                    normals[index] = 0xffff8020;
                }
                if (x >= left && x < right && (y == top - 2 || y == top - 1))
                {
                    normals[index] = 0xffffe080;
                }
                if (x >= left && x < right && (y == bottom || y == bottom + 1))
                {
                    normals[index] = 0xffff2080;
                }
            }
        }
        auto color = fixture.MakeTexture(width, height, diffuse);
        auto normal = fixture.MakeTexture(width, height, normals);
        auto emission = fixture.MakeTexture(width, height, glow);
        const auto mask = fixture.GenerateMask(color.Get(), normal.Get(), false, nullptr, emission.Get());
        Require(mask[64 * width + left + 1] == 255 && mask[(top + 1) * width + 96] == 255,
                "Feathered emission lost a shaded glass margin");
        Require(
            mask[64 * width + left - 4] == 0,
            ("Pane marker crossed the left frame: " + std::to_string(mask[64 * width + left - 4])).c_str());
        Require(
            mask[(top - 4) * width + 96] == 0,
            ("Pane marker crossed the top frame: " + std::to_string(mask[(top - 4) * width + 96])).c_str());
    }
}

// Recover frosted corners beyond an oval glow marker while retaining warm and dark neutral framing.
void CheckFeatheredPaneCorners(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 160;
    std::vector<std::uint32_t> diffuse(width * height, 0xff2d465a);
    std::vector<std::uint32_t> normals(width * height);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    unsigned random = 137;
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const auto index = y * width + x;
            const bool pane = x >= 20 && x < 172 && y >= 16 && y < 144;
            if (x >= 172 || y >= 144)
            {
                diffuse[index] = 0xff303030;
            }
            random = random * 1664525u + 1013904223u;
            const unsigned normalX = pane ? 48 + (random >> 24) % 160 : 32 + (x % 3) * 96;
            random = random * 1664525u + 1013904223u;
            const unsigned normalY = pane ? 48 + (random >> 24) % 160 : 128;
            normals[index] = 0xffff0000 | (normalY << 8) | normalX;
            if (pane)
            {
                const float dx = (float(x) - 96) / 72;
                const float dy = (float(y) - 80) / 61;
                const auto emission = unsigned(std::clamp((1 - dx * dx - dy * dy) * 160, 0.f, 160.f));
                // Neutral directional frosting surrounds a cooler lit center.
                // Relative warmth alone must not turn these corners into wood.
                const unsigned blue = 80 + emission * 24 / 160;
                diffuse[index] = 0xff005a50 | (blue << 16);
                if ((x < 52 || x >= 140) && (y < 48 || y >= 112))
                {
                    normals[index] = 0xffff8000 | (80 + (x % 3) * 48);
                }
                glow[index] = 0xff000000 | emission * 0x010101;
            }
        }
    }
    // A textured unlit matte beside the pane has no glass marker of its own.
    // A protected dark separator must prevent repair from borrowing the pane's marker.
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 16; x < 20; ++x)
        {
            diffuse[y * width + x] = 0xff0c0c0c;
            normals[y * width + x] = 0xffff8080;
        }
    }
    for (unsigned y = 40; y < 120; ++y)
    {
        for (unsigned x = 4; x < 16; ++x)
        {
            diffuse[y * width + x] = 0xff404040;
            normals[y * width + x] = 0xffff0000 | ((y % 2 ? 104u : 152u) << 8) | (x % 2 ? 96u : 160u);
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto normal = fixture.MakeTexture(width, height, normals);
    auto emission = fixture.MakeTexture(width, height, glow);
    const auto mask = fixture.GenerateMask(color.Get(), normal.Get(), false, nullptr, emission.Get());
    for (unsigned y : {24u, 135u})
    {
        for (unsigned x : {28u, 163u})
        {
            Require(mask[y * width + x] == 255, "An oval emissive marker left a rectangular pane corner opaque");
        }
    }
    Require(mask[24 * width + 12] == 0 && mask[8 * width + 28] == 0 && mask[151 * width + 163] == 0 &&
                mask[80 * width + 180] == 0,
            "Corner recovery crossed the surrounding frame");
    Require(mask[80 * width + 10] == 0, "Corner repair crossed protected leading into an unlit matte");
}

// Fit repeated straight panes, remove detached rail fringes, and retain glass corners and interior holes.
void CheckRectangularPaneContours()
{
    constexpr unsigned width = 256, height = 256;
    std::vector<std::uint8_t> mask(width * height);
    for (unsigned top : {16u, 144u})
    {
        for (unsigned left : {16u, 144u})
        {
            for (unsigned y = top; y < top + 96; ++y)
            {
                for (unsigned x = left; x < left + 96; ++x)
                {
                    const bool corner = (x < left + 5 || x >= left + 91) &&
                                        (y < top + 5 || y >= top + 91);
                    mask[y * width + x] = corner ? 0 : 255;
                }
            }
            for (unsigned x = left + 32; x < left + 56; ++x)
            {
                mask[(top - 1) * width + x] = 255;
                mask[(top + 96) * width + x] = 255;
            }
        }
    }
    for (unsigned y = 60; y < 68; ++y)
    {
        for (unsigned x = 60; x < 68; ++x)
        {
            mask[y * width + x] = 0;
        }
    }
    Require(ws::RegularizeRectangularApertures(mask, width, height), "Repeated straight panes were not fitted");
    for (unsigned top : {16u, 144u})
    {
        for (unsigned left : {16u, 144u})
        {
            Require(mask[top * width + left] == 255 && mask[(top + 95) * width + left + 95] == 255,
                    "Straightening the rails closed a pane corner");
            Require(mask[(top - 1) * width + left + 40] == 0 &&
                        mask[(top + 96) * width + left + 40] == 0,
                    "A straight pane retained a leaked wood fringe");
        }
    }
    Require(mask[64 * width + 64] == 0, "Rectangular contour fitting erased an interior opaque feature");
}

// Keep an inset pane and its enclosing leading separate from a repeated pane column.
void CheckNestedPaneContours()
{
    constexpr unsigned width = 256, height = 256;
    std::vector<std::uint8_t> mask(width * height);
    for (unsigned y = 8; y < 248; ++y)
    {
        for (unsigned x = 8; x < 248; ++x)
        {
            const bool surround = x < 92 || x >= 164 || y < 92 || y >= 164;
            const bool inset = x >= 96 && x < 160 && y >= 96 && y < 160;
            mask[y * width + x] = surround || inset ? 255 : 0;
        }
    }
    const auto original = mask;
    Require(!ws::RegularizeRectangularApertures(mask, width, height) && mask == original,
            "Nested glass regions were fitted across their opaque enclosing frame");
}

// Preserve curved glass even when several circular panes share a column.
void CheckCurvedPaneContours()
{
    constexpr unsigned width = 128, height = 256;
    std::vector<std::uint8_t> mask(width * height);
    for (unsigned centerY : {64u, 192u})
    {
        for (unsigned y = centerY - 40; y <= centerY + 40; ++y)
        {
            for (unsigned x = 24; x <= 104; ++x)
            {
                const int dx = int(x) - 64, dy = int(y) - int(centerY);
                mask[y * width + x] = dx * dx + dy * dy <= 1600 ? 255 : 0;
            }
        }
    }
    const auto original = mask;
    Require(!ws::RegularizeRectangularApertures(mask, width, height) && mask == original,
            "A repeated curved pane was forced into a rectangle");
}

// Retain broad and narrow black bars when a feathered, coarse glow omits them.
void CheckFeatheredFrameAndGrain(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 160;
    std::vector<std::uint32_t> diffuse(width * height, 0xff404040);
    std::vector<std::uint32_t> normals(width * height, 0xffff8080);
    std::vector<std::uint32_t> glow(width * height / 4, 0xff000000);
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const auto index = y * width + x;
            const bool pane = x >= 24 && x < 168 && y >= 20 && y < 140;
            if (pane)
            {
                diffuse[index] = 0xff646e68;
                normals[index] = 0xffff0000 | ((y % 2 ? 140u : 116u) << 8) | (x % 2 ? 140u : 116u);
                const bool bar = (x >= 56 && x < 65) || x == 88 || (y >= 80 && y < 84);
                if (bar)
                {
                    diffuse[index] = 0xff101010;
                }
                // Dark colored artwork remains glass; width alone is not frame evidence.
                if (x >= 110 && x < 125 && y >= 44 && y < 64)
                {
                    diffuse[index] = 0xff402010;
                }
                // A smooth grain patch at the shaded edge must not leave a
                // rectangular opaque bite in otherwise continuous glass.
                if (x < 31 && y >= 44 && y < 49)
                {
                    normals[index] = 0xffff8080;
                }
            }
            if (!(x % 2) && !(y % 2))
            {
                const int distance = std::min({int(x) - 24, 167 - int(x), int(y) - 20, 139 - int(y)});
                const auto emission = unsigned(std::clamp((distance + 2) * 5, 0, 160));
                glow[y / 2 * (width / 2) + x / 2] = 0xff000000 | emission * 0x010101;
            }
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto normal = fixture.MakeTexture(width, height, normals);
    auto emission = fixture.MakeTexture(width / 2, height / 2, glow);
    const auto mask = fixture.GenerateMask(color.Get(), normal.Get(), false, nullptr, emission.Get());
    for (unsigned y = 32; y < 128; ++y)
    {
        Require(mask[y * width + 60] == 0 && mask[y * width + 88] == 0,
                ("Feathered emission erased framing at row " + std::to_string(y) + ": " +
                 std::to_string(mask[y * width + 60]) + ", " + std::to_string(mask[y * width + 88])).c_str());
    }
    for (unsigned x = 36; x < 156; ++x)
    {
        Require(mask[82 * width + x] == 0, "Coarse glow opened a horizontal frame");
    }
    Require(mask[46 * width + 26] == 255 && mask[46 * width + 23] == 0,
            "Normal grain left a blocky opaque artifact or smoothing crossed the frame");
    Require(mask[60 * width + 44] == 255 && mask[60 * width + 112] == 255,
            "Frame protection closed adjacent glass");
    Require(mask[52 * width + 117] == 255, "Broad frame detection closed colored stained-glass artwork");
}

// Keep continuous one-pixel black leading even when the emissive map omits it.
void CheckThinEmissiveLeading(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 160, height = 128;
    std::vector<std::uint32_t> diffuse(width * height, 0xff080808);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 12; y < height - 12; ++y)
    {
        for (unsigned x = 12; x < width - 12; ++x)
        {
            const auto index = y * width + x;
            const bool ring = std::abs(std::hypot(float(x) - 112.f, float(y) - 64.f) - 20.f) < 0.6f;
            const bool lead = x == 48 || x == y / 3 + 72 || ring;
            diffuse[index] = lead ? 0xff141414 : 0xff606c64;
            // Emission describes the broad pane and contains no fine leading.
            glow[index] = 0xff707070;
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto emission = fixture.MakeTexture(width, height, glow);
    const auto mask = fixture.GenerateMask(color.Get(), nullptr, false, nullptr, emission.Get());
    for (unsigned y = 44; y <= 84; ++y)
    {
        for (unsigned x = 92; x <= 132; ++x)
        {
            if (std::abs(std::hypot(float(x) - 112.f, float(y) - 64.f) - 20.f) < 0.6f)
            {
                Require(mask[y * width + x] == 0, "Emissive classification left a gap in curved leading");
            }
        }
    }
    for (unsigned y = 20; y < height - 20; ++y)
    {
        Require(mask[y * width + 48] == 0 && mask[y * width + y / 3 + 72] == 0,
                "Emissive classification left gaps in thin opaque leading");
        Require(mask[y * width + 32] == 255 && mask[y * width + 140] == 255,
                "Leading protection closed adjacent glass");
    }
}

// Cleanup must not turn a small clear ring into a new isolated one-pixel opening.
void CheckFinalMaskIslands(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 128, height = 96;
    std::vector<std::uint32_t> diffuse(width * height, 0xff080808);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 16; y < 80; ++y)
    {
        for (unsigned x = 16; x < 88; ++x)
        {
            diffuse[y * width + x] = 0xff606c64;
            glow[y * width + x] = 0xff707070;
        }
    }
    for (unsigned y = 44; y < 47; ++y)
    {
        for (unsigned x = 108; x < 111; ++x)
        {
            if (x != 109 || y != 45)
            {
                diffuse[y * width + x] = 0xff606c64;
                glow[y * width + x] = 0xff707070;
            }
        }
    }
    // A lone dark texel inside a pane should disappear rather than survive as an island.
    diffuse[48 * width + 48] = 0xff080808;
    glow[48 * width + 48] = 0xff000000;
    for (unsigned y = 16; y < 40; ++y)
    {
        diffuse[y * width + 120] = 0xff606c64;
        glow[y * width + 120] = 0xff707070;
    }
    diffuse[0] = 0xff606c64;
    glow[0] = 0xff707070;
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto emission = fixture.MakeTexture(width, height, glow);
    const auto mask = fixture.GenerateMask(color.Get(), nullptr, false, nullptr, emission.Get());
    Require(mask[48 * width + 48] == 255, "Cleanup retained an isolated opaque pixel in glass");
    Require(mask[0] == 0, "Cleanup retained an isolated pixel on the texture edge");
    for (unsigned y = 16; y < 40; ++y)
    {
        Require(mask[y * width + 120] == 0, "Cleanup retained a small one-pixel-wide glass island");
    }
    for (unsigned y = 43; y < 48; ++y)
    {
        for (unsigned x = 107; x < 112; ++x)
        {
            Require(mask[y * width + x] == 0, "Cleanup created a new isolated clear pixel");
        }
    }
}

// Smooth spikes and notches with or without companion maps, without shifting a straight edge.
void CheckSmoothEmissiveContours(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 128, height = 96;
    std::vector<std::uint32_t> diffuse(width * height, 0xff080808);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 16; y < 80; ++y)
    {
        for (unsigned x = 24; x < 104; ++x)
        {
            diffuse[y * width + x] = 0xff606060;
            glow[y * width + x] = 0xff707070;
        }
        if (y % 4 == 0)
        {
            diffuse[y * width + 23] = 0xff606060;
            glow[y * width + 23] = 0xff707070;
            diffuse[y * width + 103] = 0xff080808;
            glow[y * width + 103] = 0xff000000;
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto emission = fixture.MakeTexture(width, height, glow);
    for (auto* companion : {static_cast<ID3D11ShaderResourceView*>(nullptr), emission.Get()})
    {
        const auto mask = fixture.GenerateMask(color.Get(), nullptr, false, nullptr, companion);
        for (unsigned y = 24; y < 72; ++y)
        {
            Require(mask[y * width + 23] == 0 && mask[y * width + 24] == 255,
                    "Contour cleanup retained a one-pixel spike or eroded the straight edge");
            Require(mask[y * width + 103] == 255 && mask[y * width + 104] == 0,
                    "Contour cleanup retained a one-pixel notch or crossed the frame");
        }
    }
}

// Verify bright reflections with shaded edges do not require a sharp diffuse brightness step.
void CheckShadedReflection(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 256, height = 192;
    std::vector<std::uint32_t> diffuse(width * height, 0xff333333);
    std::vector<std::uint32_t> reflection(width * height, 0xff000000);
    for (unsigned y = 20; y < height - 20; ++y)
    {
        for (unsigned x = 20; x < width - 20; ++x)
        {
            const auto index = y * width + x;
            const auto distance = std::min({x - 20, width - 21 - x, y - 20, height - 21 - y});
            const unsigned light = distance >= 8 ? 150 : 40 + distance * 10;
            const unsigned reflectance = distance >= 4 ? 200 : 32 + distance * 32;
            diffuse[index] = 0xff000000 | light * 0x010101;
            reflection[index] = 0xff000000 | reflectance * 0x010101;
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto hint = fixture.MakeTexture(width, height, reflection);
    const auto detected = fixture.GenerateMask(color.Get(), nullptr, false, hint.Get());
    Require(detected[50 * width + 100] == 255 && detected[50 * width + 21] == 255 &&
                detected[50 * width + 18] == 0 && detected[0] == 0,
            "Reflection threshold lost shaded glass or opened the matte");
}

// Verify coarse glass coverage preserves diffuse lead, shaded glass, and opaque stone.
void CheckMaterialMask(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 256, height = 192;
    constexpr unsigned maskWidth = width / 4, maskHeight = height / 4;
    std::vector<std::uint32_t> diffuse(width * height);
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const bool window = x >= 40 && x < 216 && y >= 32 && y < 160;
            const bool lead = std::abs(3 * (x - 128) - 2 * (y - 96)) <= 4;
            // The lead is brighter than some shaded glass and needs local contrast.
            const unsigned value = !window ? 55 + (x * 13 + y * 7) % 25 : lead ? 90 : (x < 65 ? 85 : 150);
            diffuse[y * width + x] = 0xff000000 | value * 0x010101;
        }
    }
    std::vector<std::uint32_t> coarse(maskWidth * maskHeight, 0xff000000);
    for (unsigned y = 8; y < 40; ++y)
    {
        for (unsigned x = 10; x < 54; ++x)
        {
            // The mask marks the panes but blurs the lead at its lower resolution.
            const bool nearLead = std::abs(3 * (int(x) - 32) - 2 * (int(y) - 24)) <= 5;
            const unsigned value = nearLead ? 12 : (x < 16 ? 7 : 100);
            coarse[y * maskWidth + x] |= value * 0x010101;
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto srgb = fixture.MakeTexture(width, height, diffuse, true);
    auto mask = fixture.MakeTexture(maskWidth, maskHeight, coarse);
    const auto detect = [&](ID3D11ShaderResourceView* source, bool decode, ID3D11ShaderResourceView* hint)
    { return fixture.GenerateMask(source, nullptr, decode, nullptr, nullptr, hint); };
    const auto found = detect(color.Get(), false, mask.Get());
    // Allow a few boundary disagreements from sRGB conversion precision.
    const auto decoded = detect(srgb.Get(), true, mask.Get());
    unsigned different = 0;
    for (size_t i = 0; i < found.size(); ++i)
    {
        different += found[i] != decoded[i];
    }
    Require(different < found.size() / 200, "sRGB decoding changed material-mask coverage");
    for (const auto* result : {&found, &decoded})
    {
        Require((*result)[96 * width + 52] == 255, "Coarse material evidence lost shaded glass");
        Require((*result)[96 * width + 162] == 255, "Coarse material evidence lost bright glass");
        Require((*result)[96 * width + 128] == 0, "Coarse material evidence opened diagonal lead");
        Require((*result)[96 * width + 20] == 0, "Coarse material evidence opened stone");
    }

    // A material map from a different layout or with no contrast must fall back.
    auto uniform =
        fixture.MakeTexture(maskWidth, maskHeight, std::vector<std::uint32_t>(coarse.size(), 0xff606060));
    std::rotate(coarse.begin(), coarse.begin() + 23 * maskWidth, coarse.end());
    auto displaced = fixture.MakeTexture(maskWidth, maskHeight, coarse);
    const auto fallback = detect(color.Get(), false, nullptr);
    Require(found != fallback && fallback == detect(color.Get(), false, uniform.Get()) &&
                fallback == detect(color.Get(), false, displaced.Get()),
            "An unrelated material mask changed the diffuse fallback");

    // Use the same coverage sampler and surface splitter as placement.
    const std::vector<ws::Vec3> positions{{0, 0, 0},  {16, 0, 0}, {16, 0, 32}, {0, 0, 32},
                                          {32, 0, 0}, {48, 0, 0}, {48, 0, 32}, {32, 0, 32}};
    const std::vector<ws::UVPoint> uv{{.64f, .4f}, {.75f, .4f}, {.75f, .6f}, {.64f, .6f},
                                      {.02f, .4f}, {.1f, .4f},  {.1f, .6f},  {.02f, .6f}};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    const auto glass = ws::WindowGlassTriangles(
        uv, indices,
        [&](float u, float v) { return found[unsigned(v * height) * width + unsigned(u * width)] >= 128; });
    const auto surfaces = ws::SplitWindowSurfaces(
        positions, indices, std::vector<ws::IndexRange>{{0, unsigned(indices.size())}}, glass);
    Require(surfaces.size() == 1 && surfaces.front().center.x < 16,
            "Placement should see the glass quad and ignore the stone quad");
}

// Verify separated glass palettes preserve shadowed glass and crisp opaque dividers.
void CheckSeparatedGlassPalettes(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 192, height = 128;
    for (bool cool : {true, false})
    {
        std::vector<std::uint32_t> diffuse(width * height);
        std::vector<std::uint32_t> normals(width * height);
        std::vector<std::uint8_t> expected(width * height);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const auto index = y * width + x;
                // Slanted leading separates two panes and the lower edge is darkly shaded.
                const int divider = 83 + static_cast<int>(y / 6);
                const bool glass =
                    x >= 14 && x < 180 && y >= 15 && y < 114 && std::abs(static_cast<int>(x) - divider) > 2;
                expected[index] = glass ? 255 : 0;
                const unsigned grain = (x * 17 + y * 13) % 16;
                const unsigned shade = (height - y) / 2 + grain;
                const unsigned red = glass ? (cool ? 3 + shade / 2 : 75 + shade) : 38 + grain;
                const unsigned green = glass ? (cool ? red + 2 : red - 8) : red - 2;
                const unsigned blue = glass ? (cool ? red + 7 : red - 30) : red - 5;
                diffuse[index] = 0xff000000 | (blue << 16) | (green << 8) | red;
                // Frost embossing produces large point slopes throughout the pane.
                normals[index] = 0xffff0000 | ((98 + (x % 3) * 30) << 8) | (72 + (y % 3) * 48);
            }
        }
        const auto color = fixture.MakeTexture(width, height, diffuse);
        const auto srgbColor = fixture.MakeTexture(width, height, diffuse, true);
        const auto normal = fixture.MakeTexture(width, height, normals);
        const auto mask = fixture.GenerateMask(color.Get(), normal.Get());
        Require(mask == expected && fixture.GenerateMask(srgbColor.Get(), normal.Get(), true) == expected,
                "The atlas palette lost shaded glass or crossed a dark divider");

        // Feed the generated texels into the same UV filter and splitter used for placement.
        const std::vector<ws::Vec3> positions{{0, 0, 0},  {16, 0, 0}, {16, 0, 32}, {0, 0, 32},
                                              {32, 0, 0}, {48, 0, 0}, {48, 0, 32}, {32, 0, 32}};
        const std::vector<ws::UVPoint> uv{{.2f, .25f},  {.4f, .25f},  {.4f, .75f},  {.2f, .75f},
                                          {.01f, .25f}, {.05f, .25f}, {.05f, .75f}, {.01f, .75f}};
        const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        const auto glass = ws::WindowGlassTriangles(
            uv, indices, [&](float u, float v)
            { return mask[unsigned(v * height) * width + unsigned(u * width)] >= 128; });
        const auto surfaces = ws::SplitWindowSurfaces(
            positions, indices, std::vector<ws::IndexRange>{{0, unsigned(indices.size())}}, glass);
        Require(surfaces.size() == 1 && surfaces.front().center.x < 16,
                "Placement promoted an opaque atlas region to a window");
    }
}

// Verify the texel budget preserves small elongated textures and bounds larger atlases.
void CheckMaskSize(TextureMaskFixture& fixture)
{
    // Odd dispatch edges are covered without shrinking an already small atlas.
    auto large = fixture.MakeTexture(2049, 17, std::vector<std::uint32_t>(2049 * 17, 0xff606060));
    auto bounded = fixture.GenerateMask(large.Get());
    Require(bounded.size() == 2049 * 17 && bounded.back() > 250,
            "Mask size cap or partial compute group failed");
    auto square = fixture.MakeTexture(2049, 2049, std::vector<std::uint32_t>(2049 * 2049, 0xff606060));
    auto reduced = fixture.GenerateMask(square.Get());
    Require(reduced.size() <= 1024 * 1024 && reduced.size() > 1023 * 1023 && reduced.back() > 250,
            "A larger square atlas exceeded the texel budget or lost its last dispatch group");
}

// Preserve one-texel leading in a tall atlas that fits the same bounded pixel budget.
void CheckTallLeadingResolution(TextureMaskFixture& fixture)
{
    constexpr unsigned width = 512, height = 2048;
    std::vector<std::uint32_t> diffuse(width * height, 0xff080808);
    std::vector<std::uint32_t> glow(width * height, 0xff000000);
    for (unsigned y = 32; y < height - 32; ++y)
    {
        for (unsigned x = 100; x < 412; ++x)
        {
            if (x != 249 && y != 1291)
            {
                diffuse[y * width + x] = 0xff606060;
                glow[y * width + x] = 0xff777777;
            }
        }
    }
    auto color = fixture.MakeTexture(width, height, diffuse);
    auto emission = fixture.MakeTexture(width, height, glow);
    const auto mask = fixture.GenerateMask(color.Get(), nullptr, false, nullptr, emission.Get());
    Require(mask.size() == width * height, "A tall atlas lost leading through unnecessary downsampling");
    Require(mask[1440 * width + 249] == 0 && mask[1291 * width + 180] == 0 &&
                mask[1440 * width + 220] == 255 && mask[1250 * width + 180] == 255,
            "Tall-atlas detection erased thin leading or closed adjacent panes");
}

// Verify classification uses the streamed view rather than a hidden mip.
void CheckExposedMip(TextureMaskFixture& fixture)
{
    // Classify the SRV's exposed mip, rather than hidden higher-resolution data.
    D3D11_TEXTURE2D_DESC mipDesc{};
    mipDesc.Width = 8;
    mipDesc.Height = 4;
    mipDesc.MipLevels = 2;
    mipDesc.ArraySize = mipDesc.SampleDesc.Count = 1;
    mipDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    mipDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::array<std::uint32_t, 32> hidden{};
    for (unsigned i = 0; i < hidden.size(); ++i)
    {
        hidden[i] = i % 8 < 4 ? 0xff3030b0 : 0xffb05030;
    }
    std::array<std::uint32_t, 8> exposed{};
    exposed.fill(0xff606060);
    const D3D11_SUBRESOURCE_DATA mipData[]{{hidden.data(), 32, 0}, {exposed.data(), 16, 0}};
    ComPtr<ID3D11Texture2D> mipTexture;
    CheckD3D(fixture.device->CreateTexture2D(&mipDesc, mipData, &mipTexture));
    D3D11_SHADER_RESOURCE_VIEW_DESC mipView{};
    mipView.Format = mipDesc.Format;
    mipView.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    mipView.Texture2D.MostDetailedMip = 1;
    mipView.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> streamed;
    CheckD3D(fixture.device->CreateShaderResourceView(mipTexture.Get(), &mipView, &streamed));
    auto streaming = fixture.GenerateMask(streamed.Get());
    Require(streaming.size() == 8 && streaming.front() > 250 && streaming.back() > 250,
            "Hidden texture mip changed the generated aperture");
    Require(!fixture.IsStainedGlass(streamed.Get()), "Hidden texture mip changed the glass palette");
    mipView.Texture2D.MostDetailedMip = 0;
    ComPtr<ID3D11ShaderResourceView> fullResolution;
    CheckD3D(fixture.device->CreateShaderResourceView(mipTexture.Get(), &mipView, &fullResolution));
    Require(fixture.IsStainedGlass(fullResolution.Get()), "The contrasting full-resolution artwork was not classified");
}

// Verify invalid inputs preserve the original material.
void CheckInvalidInput(TextureMaskFixture& fixture)
{
    ComPtr<ID3D11ShaderResourceView> invalid;
    Require(
        FAILED(ws::MakeTextureAperture(fixture.device.Get(), fixture.context.Get(), fixture.shader.Get(),
                                       nullptr, nullptr, false, &invalid, fixture.atlasClassifier.Get())) &&
            !invalid,
        "Invalid texture did not preserve the original window");
}

// The runtime detector must let frames continue while its CPU worker is busy.
void CheckResumableAperture(TextureMaskFixture& fixture)
{
    std::vector<std::uint32_t> pixels(w * h, 0xff080808);
    for (unsigned y = 4; y < 28; ++y)
    {
        for (unsigned x = 4; x < 60; ++x)
        {
            pixels[y * w + x] = x < 24 ? 0x00404040 : x < 32 ? 0xff080808 : x < 48 ? 0xffb0b0b0 : 0xff204080;
        }
    }
    const auto diffuse = fixture.MakeTexture(w, h, pixels);
    const auto expected = fixture.GenerateMask(diffuse.Get());
    Require(expected[16 * w + 12] > 250 && expected[16 * w + 28] < 5,
            "resumable aperture fixture did not distinguish glass and leading");

    ws::LatestTaskWorker worker;
    std::promise<void> releaseWorker, workerStarted;
    auto holdWorker = worker.Submit([&workerStarted, release = releaseWorker.get_future()]
                                  {
                                      workerStarted.set_value();
                                      release.wait();
                                  });
    workerStarted.get_future().get();
    HRESULT result = E_FAIL;
    ComPtr<ID3D11ShaderResourceView> mask;
    auto task = ws::MakeTextureApertureIncrementally(
        fixture.device.Get(), fixture.context.Get(), fixture.shader.Get(), diffuse.Get(), nullptr, false,
        mask.GetAddressOf(), fixture.atlasClassifier.Get(), nullptr, nullptr, nullptr, nullptr, nullptr,
        &worker, result);
    for (unsigned frame = 0; frame < 20; ++frame)
    {
        // Simulate the engine restoring its own state between world frames.
        fixture.context->ClearState();
        Require(task.Resume() && !mask, "runtime aperture finished before the worker became available");
        fixture.context->Flush();
    }
    releaseWorker.set_value();
    holdWorker.get();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (task && std::chrono::steady_clock::now() < deadline)
    {
        fixture.context->ClearState();
        task.Resume();
        fixture.context->Flush();
        std::this_thread::yield();
    }
    CheckD3D(result);
    Require(mask && !task && fixture.ReadMask(*mask.Get()) == expected,
            "yielding to world frames changed the completed aperture");
}

// Cached bytecode must create independent feature shaders for each graphics device.
void CheckFeatureShaderDevices(TextureMaskFixture& fixture)
{
    test::SoftwareDevice other;
    ComPtr<ID3D11ComputeShader> first, second;
    CheckD3D(ws::CreateApertureFeatureShader(fixture.device.Get(), &first));
    CheckD3D(ws::CreateApertureFeatureShader(other.device.Get(), &second));
    ComPtr<ID3D11Device> firstOwner, secondOwner;
    first->GetDevice(&firstOwner);
    second->GetDevice(&secondOwner);
    Require(firstOwner.Get() == fixture.device.Get() && secondOwner.Get() == other.device.Get(),
            "Feature shader caching retained a shader from another graphics device");
}
// Average source texels before feature capture while retaining authored colors and both material alpha channels.
void CheckDownsampledMaterialChannels(TextureMaskFixture& fixture)
{
    constexpr unsigned sourceSize = 16, maskSize = 8;
    std::vector<std::uint32_t> diffuse(sourceSize * sourceSize), normals(diffuse.size());
    for (unsigned y = 0; y < sourceSize; ++y) for (unsigned x = 0; x < sourceSize; ++x)
    {
        diffuse[y * sourceSize + x] = ((x % 2 ? 240u : 10u) << 24) | 0x00804000 | (x % 2 ? 255u : 0u);
        normals[y * sourceSize + x] = ((y % 2 ? 230u : 30u) << 24) | 0x00ff0000 |
            ((y % 2 ? 192u : 64u) << 8) | (x % 2 ? 192u : 64u);
    }
    const auto normal = fixture.MakeTexture(sourceSize, sourceSize, normals);
    for (bool srgb : {false, true})
    {
        const auto color = fixture.MakeTexture(sourceSize, sourceSize, diffuse, srgb);
        D3D11_TEXTURE2D_DESC description{};
        description.Width = description.Height = maskSize;
        description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
        description.Format = DXGI_FORMAT_R8_UNORM;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<std::uint8_t> seed(maskSize * maskSize, 255);
        D3D11_SUBRESOURCE_DATA data{seed.data(), maskSize, 0};
        ComPtr<ID3D11Texture2D> texture;
        CheckD3D(fixture.device->CreateTexture2D(&description, &data, &texture));
        const unsigned options[]{1, srgb ? 1u : 0u, 0, 0};
        D3D11_BUFFER_DESC bufferDescription{};
        bufferDescription.ByteWidth = sizeof(options);
        bufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        data = {options, 0, 0};
        ComPtr<ID3D11Buffer> constants;
        CheckD3D(fixture.device->CreateBuffer(&bufferDescription, &data, &constants));
        auto* buffer = constants.Get();
        fixture.context->CSSetConstantBuffers(0, 1, &buffer);
        D3D11_SAMPLER_DESC sampling{};
        sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampling.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        CheckD3D(fixture.device->CreateSamplerState(&sampling, &sampler));
        auto* state = sampler.Get();
        fixture.context->CSSetSamplers(0, 1, &state);
        ws::ApertureAnalysis evidence;
        CheckD3D(ws::RefineTextureApertureEdges(fixture.device.Get(), fixture.context.Get(), texture.Get(),
            color.Get(), normal.Get(), false, nullptr, nullptr, nullptr, nullptr, &evidence));
        Require(evidence.width == maskSize && evidence.height == maskSize && evidence.sourceFlags == 1,
                "Material feature dimensions or map-presence flags changed");
        for (const auto& feature : evidence.features)
        {
            Require(std::abs(int(feature.red) - 128) <= 1 && std::abs(int(feature.green) - 64) <= 1 &&
                    std::abs(int(feature.blue) - 128) <= 1, "Downsampling discarded thin source color evidence");
            Require(feature.diffuseAlpha == 125 && feature.normalAlpha == 130,
                    "Material alpha channels were discarded or treated as binary transparency");
            Require(feature.rawNormalX == 128 && feature.rawNormalY == 128,
                    "Downsampling changed raw normal-map channel meanings");
        }
    }
}
} // namespace
// Run synthetic material and aperture regression cases.
int main()
{
    TextureMaskFixture fixture;
    return test::Run({
        {"background aperture generation", [&] { CheckResumableAperture(fixture); }},
        {"CheckStainedGlassClassification", [&] { CheckStainedGlassClassification(fixture); }},
        {"CheckMutedStainedGlassClassification", [&] { CheckMutedStainedGlassClassification(fixture); }},
        {"CheckGlassClassification", [&] { CheckGlassClassification(fixture); }},
        {"CheckTextureReplacer", [&] { CheckTextureReplacer(fixture); }},
        {"CheckMottledGlass", [&] { CheckMottledGlass(fixture); }},
        {"CheckRaisedBars", [&] { CheckRaisedBars(fixture); }},
        {"CheckWeatheredWood", [&] { CheckWeatheredWood(fixture); }},
        {"CheckShallowBevels", [&] { CheckShallowBevels(fixture); }},
        {"CheckIsolatedClearPatches", [&] { CheckIsolatedClearPatches(fixture); }},
        {"CheckAtlasPadding", [&] { CheckAtlasPadding(fixture); }},
        {"CheckSinglePixelGlass", [&] { CheckSinglePixelGlass(fixture); }},
        {"CheckNormalEvidence", [&] { CheckNormalEvidence(fixture); }},
        {"CheckMutedTintedGlass", [&] { CheckMutedTintedGlass(fixture); }},
        {"CheckBroadDarkFrames", [&] { CheckBroadDarkFrames(fixture); }},
        {"CheckDirectionalWarmGrain", [&] { CheckDirectionalWarmGrain(fixture); }},
        {"CheckEnvironmentMask", [&] { CheckEnvironmentMask(fixture); }},
        {"CheckAlignedGlow", [&] { CheckAlignedGlow(fixture); }},
        {"CheckColoredEmissiveGlass", [&] { CheckColoredEmissiveGlass(fixture); }},
        {"CheckNeutralEmissiveFrames", [&] { CheckNeutralEmissiveFrames(fixture); }},
        {"CheckTexturedGlow", [&] { CheckTexturedGlow(fixture); }},
        {"CheckFeatheredGlowMargins", [&] { CheckFeatheredGlowMargins(fixture); }},
        {"CheckFeatheredPaneCorners", [&] { CheckFeatheredPaneCorners(fixture); }},
        {"CheckRectangularPaneContours", [&] { CheckRectangularPaneContours(); }},
        {"CheckCurvedPaneContours", [&] { CheckCurvedPaneContours(); }},
        {"CheckNestedPaneContours", [&] { CheckNestedPaneContours(); }},
        {"CheckFeatheredFrameAndGrain", [&] { CheckFeatheredFrameAndGrain(fixture); }},
        {"CheckThinEmissiveLeading", [&] { CheckThinEmissiveLeading(fixture); }},
        {"CheckFinalMaskIslands", [&] { CheckFinalMaskIslands(fixture); }},
        {"CheckSmoothEmissiveContours", [&] { CheckSmoothEmissiveContours(fixture); }},
        {"CheckShadedReflection", [&] { CheckShadedReflection(fixture); }},
        {"CheckMaterialMask", [&] { CheckMaterialMask(fixture); }},
        {"CheckSeparatedGlassPalettes", [&] { CheckSeparatedGlassPalettes(fixture); }},
        {"CheckMaskSize", [&] { CheckMaskSize(fixture); }},
        {"CheckTallLeadingResolution", [&] { CheckTallLeadingResolution(fixture); }},
        {"CheckExposedMip", [&] { CheckExposedMip(fixture); }},
        {"CheckInvalidInput", [&] { CheckInvalidInput(fixture); }},
        {"CheckFeatureShaderDevices", [&] { CheckFeatureShaderDevices(fixture); }},
        {"CheckDownsampledMaterialChannels", [&] { CheckDownsampledMaterialChannels(fixture); }},
    });
}
