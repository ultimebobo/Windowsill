#include "scene/CaptureBudget.h"

namespace ws
{
namespace
{
std::uint64_t TextureBytes(ID3D11Resource* resource)
{
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC descriptor{};
    texture->GetDesc(&descriptor);
    const bool bc8 =
        (descriptor.Format >= DXGI_FORMAT_BC1_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC1_UNORM_SRGB) ||
        (descriptor.Format >= DXGI_FORMAT_BC4_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC4_SNORM);
    const bool bc16 =
        (descriptor.Format >= DXGI_FORMAT_BC2_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC3_UNORM_SRGB) ||
        (descriptor.Format >= DXGI_FORMAT_BC5_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC5_SNORM) ||
        (descriptor.Format >= DXGI_FORMAT_BC6H_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC7_UNORM_SRGB);
    unsigned bytesPerPixel = 4;
    if (descriptor.Format >= DXGI_FORMAT_R32G32B32A32_TYPELESS &&
        descriptor.Format <= DXGI_FORMAT_R32G32B32A32_SINT)
    {
        bytesPerPixel = 16;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R32G32B32_TYPELESS &&
             descriptor.Format <= DXGI_FORMAT_R32G32B32_SINT)
    {
        bytesPerPixel = 12;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R16G16B16A16_TYPELESS &&
             descriptor.Format <= DXGI_FORMAT_R32G32_SINT)
    {
        bytesPerPixel = 8;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R8_TYPELESS && descriptor.Format <= DXGI_FORMAT_A8_UNORM)
    {
        bytesPerPixel = 1;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R8G8_TYPELESS && descriptor.Format <= DXGI_FORMAT_R16_SINT)
    {
        bytesPerPixel = 2;
    }
    std::uint64_t size = 0;
    unsigned mipWidth = descriptor.Width, mipHeight = descriptor.Height;
    for (unsigned level = 0; level < descriptor.MipLevels; ++level)
    {
        size += bc8 || bc16
                    ? static_cast<std::uint64_t>((mipWidth + 3) / 4) * ((mipHeight + 3) / 4) * (bc8 ? 8 : 16)
                    : static_cast<std::uint64_t>(mipWidth) * mipHeight * bytesPerPixel;
        mipWidth = std::max(1u, mipWidth / 2);
        mipHeight = std::max(1u, mipHeight / 2);
    }
    return size * descriptor.ArraySize * descriptor.SampleDesc.Count;
}
struct ResourceCharge
{
    std::uint64_t bytes{};
    std::unordered_set<ID3D11Resource*> resources;
};
ResourceCharge EstimateCharge(const Draw& draw, const std::unordered_set<ID3D11Resource*>& resources)
{
    ResourceCharge charge;
    ComPtr<ID3D11Resource> texture, normal, environment, palette, noise;
    draw.diffuse->GetResource(&texture);
    if (draw.normal)
    {
        draw.normal->GetResource(&normal);
    }
    if (draw.environment)
    {
        draw.environment->GetResource(&environment);
    }
    if (draw.palette)
    {
        draw.palette->GetResource(&palette);
    }
    if (draw.terrainNoise)
    {
        draw.terrainNoise->GetResource(&noise);
    }
    ID3D11Resource* inputs[]{draw.vertices.Get(), draw.indices.Get(), texture.Get(), normal.Get(),
                             environment.Get(),   palette.Get(),      noise.Get()};
    charge.bytes = draw.textureOwners.size() * sizeof(RE::NiPointer<RE::NiSourceTexture>) +
                   draw.animation.size() * sizeof(EffectCurve) + draw.billboards.size() * sizeof(BillboardStep);
    for (const auto& curve : draw.animation)
    {
        charge.bytes += curve.samples.size() * sizeof(float);
    }

    for (unsigned i = 0; i < std::size(inputs); ++i)
    {
        if (inputs[i] && !resources.contains(inputs[i]) && charge.resources.insert(inputs[i]).second)
        {
            if (i < 2)
            {
                D3D11_BUFFER_DESC buffer{};
                static_cast<ID3D11Buffer*>(inputs[i])->GetDesc(&buffer);
                charge.bytes += buffer.ByteWidth;
            }
            else
            {
                charge.bytes += TextureBytes(inputs[i]);
            }
        }
    }
    return charge;
}
} // namespace
void RetainWithinBudget(Snapshot& snapshot, const Config& settings)
{
    std::vector<Draw> retained;
    std::unordered_set<ID3D11Resource*> resources;
    const auto budget = static_cast<std::uint64_t>(settings.maxRetainedMiB) * 1024 * 1024;
    const auto candidates = snapshot.geometry.size();
    std::vector<bool> selected(candidates);
    // Reserve a bounded share for the skyline, then capture nearest detailed
    // scenery. Spending the entire budget on LOD can erase a city at the window.
    // The final pass uses any spare capacity for remaining distant geometry.
    struct RetentionPass
    {
        bool distant;
        unsigned maxDraws;
        std::uint64_t maxBytes;
    };
    const RetentionPass passes[]{
        {true, settings.maxDraws / 4, budget / 4}, // Reserve at most a quarter for the skyline.
        {false, settings.maxDraws, budget},        // Prioritize nearby detailed scenery.
        {true, settings.maxDraws, budget}          // Fill remaining capacity with distant scenery.
    };
    for (const auto& pass : passes)
    {
        for (size_t index = 0; index < candidates; ++index)
        {
            auto& draw = snapshot.geometry[index];
            if (selected[index] || draw.distant != pass.distant)
            {
                continue;
            }
            if (retained.size() >= pass.maxDraws)
            {
                break;
            }
            auto charge = EstimateCharge(draw, resources);
            if (snapshot.retainedBytes + charge.bytes > pass.maxBytes)
            {
                continue;
            }
            selected[index] = true;
            snapshot.retainedBytes += charge.bytes;
            for (auto* input : charge.resources)
            {
                if (input)
                {
                    resources.insert(input);
                }
            }
            retained.push_back(std::move(draw));
        }
    }
    snapshot.geometry = std::move(retained);
}
} // namespace ws
