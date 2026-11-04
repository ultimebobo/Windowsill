#include "D3DTestSupport.h"
#include "windows/TextureAperture.h"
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
    ComPtr<ID3D11ComputeShader> shader;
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
    }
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
    std::vector<std::uint8_t> GenerateMask(ID3D11ShaderResourceView* color,
                                           ID3D11ShaderResourceView* normal = nullptr, bool srgb = false)
    {
        ComPtr<ID3D11ShaderResourceView> output;
        CheckD3D(
            ws::MakeTextureAperture(device.Get(), context.Get(), shader.Get(), color, normal, srgb, &output));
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
    Require(padding[0] < 5 && padding[16 * w + 16] > 250, "Flat atlas padding was not separated from glass");
}

void CheckSinglePixelGlass(TextureMaskFixture& fixture)
{
    // A uniform, glass-only material is valid, including non-square tiny maps.
    auto plain = fixture.MakeTexture(1, 1, {0xff505050});
    Require(fixture.GenerateMask(plain.Get())[0] > 250,
            "Uniform glass-only material was rejected as padding");
}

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
}

void CheckMaskSize(TextureMaskFixture& fixture)
{
    // Bounded mask size preserves aspect ratio; odd dispatch edges are covered.
    auto large = fixture.MakeTexture(2049, 17, std::vector<std::uint32_t>(2049 * 17, 0xff606060));
    auto bounded = fixture.GenerateMask(large.Get());
    Require(bounded.size() == 1024 * 8 && bounded.back() > 250,
            "Mask size cap or partial compute group failed");
}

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

void CheckInvalidInput(TextureMaskFixture& fixture)
{
    ComPtr<ID3D11ShaderResourceView> invalid;
    Require(FAILED(ws::MakeTextureAperture(fixture.device.Get(), fixture.context.Get(), fixture.shader.Get(),
                                           nullptr, nullptr, false, &invalid)) &&
                !invalid,
            "Invalid texture did not preserve the original window");
}
} // namespace
int main()
{
    TextureMaskFixture fixture;
    return test::Run({
        {"CheckGlassClassification", [&] { CheckGlassClassification(fixture); }},
        {"CheckTextureReplacer", [&] { CheckTextureReplacer(fixture); }},
        {"CheckAtlasPadding", [&] { CheckAtlasPadding(fixture); }},
        {"CheckSinglePixelGlass", [&] { CheckSinglePixelGlass(fixture); }},
        {"CheckNormalEvidence", [&] { CheckNormalEvidence(fixture); }},
        {"CheckMaskSize", [&] { CheckMaskSize(fixture); }},
        {"CheckExposedMip", [&] { CheckExposedMip(fixture); }},
        {"CheckInvalidInput", [&] { CheckInvalidInput(fixture); }},
    });
}
