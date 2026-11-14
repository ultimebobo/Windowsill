// Verify aperture generation using synthetic diffuse, normal, and companion maps.
#include "D3DTestSupport.h"
#include "windows/TextureAperture.h"
#include "windows/WindowAlignment.h"
#include <array>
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
    ComPtr<ID3D11ComputeShader> shader, atlasClassifier;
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
        CheckD3D(ws::MakeTextureAperture(device.Get(), context.Get(), shader.Get(), color, normal, srgb, &output,
                                        atlasClassifier.Get(), environmentMask, glow, materialMask));
        ComPtr<ID3D11Resource> resource;
        output->GetResource(&resource);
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
    clear(0, 60, 1, 1);    // Even tiny texture-border openings remain usable.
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
        Require(mask[60 * width] == 255, "Cleanup closed a texture-border opening");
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
    const auto glass = ws::WindowGlassTriangles(uv, indices, [&](float u, float v)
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
    auto uninformative = fixture.MakeTexture(width, height, std::vector<std::uint32_t>(width * height, 0xff808080));
    const auto fallback = fixture.GenerateMask(color.Get());
    Require(detected != fallback && fallback == fixture.GenerateMask(color.Get(), nullptr, false, stale.Get()) &&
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
    Require(detected != fallback &&
                fallback == fixture.GenerateMask(color.Get(), nullptr, false, nullptr, uniform.Get()) &&
                fallback == fixture.GenerateMask(color.Get(), nullptr, false, nullptr, shifted.Get()),
            "An uninformative or displaced glow map changed the fallback detector");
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
            const unsigned value = !window ? 55 + (x * 13 + y * 7) % 25
                                           : lead ? 90 : (x < 65 ? 85 : 150);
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
    auto uniform = fixture.MakeTexture(maskWidth, maskHeight,
                                       std::vector<std::uint32_t>(coarse.size(), 0xff606060));
    std::rotate(coarse.begin(), coarse.begin() + 23 * maskWidth, coarse.end());
    auto displaced = fixture.MakeTexture(maskWidth, maskHeight, coarse);
    const auto fallback = detect(color.Get(), false, nullptr);
    Require(found != fallback && fallback == detect(color.Get(), false, uniform.Get()) &&
                fallback == detect(color.Get(), false, displaced.Get()),
            "An unrelated material mask changed the diffuse fallback");

    // Use the same coverage sampler and surface splitter as placement.
    const std::vector<ws::Vec3> positions{{0, 0, 0}, {16, 0, 0}, {16, 0, 32}, {0, 0, 32},
                                          {32, 0, 0}, {48, 0, 0}, {48, 0, 32}, {32, 0, 32}};
    const std::vector<ws::UVPoint> uv{{.64f, .4f}, {.75f, .4f}, {.75f, .6f}, {.64f, .6f},
                                      {.02f, .4f}, {.1f, .4f}, {.1f, .6f}, {.02f, .6f}};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    const auto glass = ws::WindowGlassTriangles(uv, indices, [&](float u, float v)
    { return found[unsigned(v * height) * width + unsigned(u * width)] >= 128; });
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
                const bool glass = x >= 14 && x < 180 && y >= 15 && y < 114 &&
                                   std::abs(static_cast<int>(x) - divider) > 2;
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
        Require(mask == expected &&
                    fixture.GenerateMask(srgbColor.Get(), normal.Get(), true) == expected,
                "The atlas palette lost shaded glass or crossed a dark divider");

        // Feed the generated texels into the same UV filter and splitter used for placement.
        const std::vector<ws::Vec3> positions{{0, 0, 0}, {16, 0, 0}, {16, 0, 32}, {0, 0, 32},
                                              {32, 0, 0}, {48, 0, 0}, {48, 0, 32}, {32, 0, 32}};
        const std::vector<ws::UVPoint> uv{{.2f, .25f}, {.4f, .25f}, {.4f, .75f}, {.2f, .75f},
                                          {.01f, .25f}, {.05f, .25f}, {.05f, .75f}, {.01f, .75f}};
        const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        const auto glass = ws::WindowGlassTriangles(uv, indices, [&](float u, float v)
        { return mask[unsigned(v * height) * width + unsigned(u * width)] >= 128; });
        const auto surfaces = ws::SplitWindowSurfaces(
            positions, indices, std::vector<ws::IndexRange>{{0, unsigned(indices.size())}}, glass);
        Require(surfaces.size() == 1 && surfaces.front().center.x < 16,
                "Placement promoted an opaque atlas region to a window");
    }
}

// Verify mask dimensions stay bounded while preserving aspect ratio.
void CheckMaskSize(TextureMaskFixture& fixture)
{
    // Bounded mask size preserves aspect ratio; odd dispatch edges are covered.
    auto large = fixture.MakeTexture(2049, 17, std::vector<std::uint32_t>(2049 * 17, 0xff606060));
    auto bounded = fixture.GenerateMask(large.Get());
    Require(bounded.size() == 1024 * 8 && bounded.back() > 250,
            "Mask size cap or partial compute group failed");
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
    hidden.fill(0xff080808);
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
}

// Verify invalid inputs preserve the original material.
void CheckInvalidInput(TextureMaskFixture& fixture)
{
    ComPtr<ID3D11ShaderResourceView> invalid;
    Require(FAILED(ws::MakeTextureAperture(fixture.device.Get(), fixture.context.Get(), fixture.shader.Get(),
                                           nullptr, nullptr, false, &invalid, fixture.atlasClassifier.Get())) &&
                !invalid,
            "Invalid texture did not preserve the original window");
}
} // namespace
// Run synthetic material and aperture regression cases.
int main()
{
    TextureMaskFixture fixture;
    return test::Run({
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
        {"CheckTexturedGlow", [&] { CheckTexturedGlow(fixture); }},
        {"CheckShadedReflection", [&] { CheckShadedReflection(fixture); }},
        {"CheckMaterialMask", [&] { CheckMaterialMask(fixture); }},
        {"CheckSeparatedGlassPalettes", [&] { CheckSeparatedGlassPalettes(fixture); }},
        {"CheckMaskSize", [&] { CheckMaskSize(fixture); }},
        {"CheckExposedMip", [&] { CheckExposedMip(fixture); }},
        {"CheckInvalidInput", [&] { CheckInvalidInput(fixture); }},
    });
}
