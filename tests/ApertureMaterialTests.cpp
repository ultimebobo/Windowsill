// Verify native shared material decisions, source-relative features, and surface-depth invariants.
#include "D3DTestSupport.h"
#include "windows/ApertureMaterialModel.h"
#include "windows/ApertureEvidence.h"
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;
namespace
{
// Compare deferred GPU decisions with CPU traversal across uploads, dispatches, and clamped neighbors.
void CheckMaterialDecisions(bool useDeferred)
{
    test::SoftwareDevice fixture;
    constexpr unsigned width = 129, height = 513;
    std::vector<ws::ApertureDescriptor> features(width * height);
    for (unsigned pixel = 0; pixel < features.size(); ++pixel)
    {
        for (unsigned channel = 0; channel < 72; ++channel)
        {
            features[pixel][channel] = std::uint8_t((pixel * 31 + channel * 67) % 256);
        }
    }
    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.ArraySize = description.MipLevels = description.SampleDesc.Count = 1;
    description.Format = DXGI_FORMAT_R8_UNORM;
    description.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11UnorderedAccessView> target;
    test::CheckD3D(fixture.device->CreateTexture2D(&description, nullptr, &texture));
    test::CheckD3D(fixture.device->CreateUnorderedAccessView(texture.Get(), nullptr, &target));
    ComPtr<ID3D11DeviceContext> deferred;
    if (useDeferred)
    {
        test::CheckD3D(fixture.device->CreateDeferredContext(0, &deferred));
    }
    HRESULT result = E_FAIL;
    auto task = ws::MakeApertureMaterialMaskIncrementally(
        fixture.device.Get(), useDeferred ? deferred.Get() : fixture.context.Get(), features, width, height,
        target.Get(), true, result);
    unsigned frames = 0;
    while (task && frames < 16)
    {
        task.Resume();
        if (useDeferred)
        {
            ComPtr<ID3D11CommandList> commands;
            test::CheckD3D(deferred->FinishCommandList(FALSE, &commands));
            fixture.context->ExecuteCommandList(commands.Get(), TRUE);
        }
        ++frames;
    }
    test::Require(!task && frames > 3, "the deferred material classifier did not complete in batches");
    test::CheckD3D(result);
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    test::CheckD3D(fixture.device->CreateTexture2D(&description, nullptr, &staging));
    fixture.context->CopyResource(staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    test::CheckD3D(fixture.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            // Resolve logical neighboring features independently from the packed shader accessor.
            const auto featureAt = [&](unsigned feature)
            {
                if (feature < 67)
                {
                    return features[y * width + x][feature];
                }
                constexpr int offsets[8][2]{{-1, 0}, {1, 0}, {0, -1}, {0, 1},
                                            {-3, 0}, {3, 0}, {0, -3}, {0, 3}};
                constexpr unsigned channels[]{0, 1, 2, 67, 68, 10, 11, 13};
                const unsigned direction = (feature - 67) / 8;
                const unsigned column =
                    unsigned(std::clamp(int(x) + offsets[direction][0], 0, int(width) - 1));
                const unsigned row = unsigned(std::clamp(int(y) + offsets[direction][1], 0, int(height) - 1));
                return features[row * width + column][channels[(feature - 67) % 8]];
            };
            float score = 0;
            for (unsigned root : ws::aperture_model::roots)
            {
                const auto* node = &ws::aperture_model::nodes[root];
                while (node->feature != 0xffffffff)
                {
                    node = &ws::aperture_model::nodes[featureAt(node->feature) <= node->value ? node->left
                                                                                              : node->right];
                }
                score += node->value;
            }
            const auto actual = static_cast<const std::uint8_t*>(mapped.pData)[y * mapped.RowPitch + x];
            if (actual != (score >= 0 ? 255 : 0))
            {
                throw std::runtime_error("GPU material rules differ from CPU traversal at (" +
                                         std::to_string(x) + ", " + std::to_string(y) + "), mask=" +
                                         std::to_string(actual) + ", score=" + std::to_string(score));
            }
        }
    }
    fixture.context->Unmap(staging.Get(), 0);
}

// Reconstruct the same recessed pane from opposite authored normal-map Y conventions.
void CheckIntegratedDepth()
{
    constexpr unsigned width = 64, height = 64;
    std::vector<ws::ApertureFeature> first(width * height), second(first.size());
    std::vector<std::uint8_t> seed(first.size());
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const float dx = float(x) - 31.5f, dy = float(y) - 31.5f;
            const float radius = std::sqrt(dx * dx + dy * dy);
            const float slope = radius > 15 && radius < 20 ? .5f : 0.f;
            auto& feature = first[y * width + x];
            feature.normalX = std::uint8_t(std::lround(127.5f - slope * dx / std::max(1.f, radius) * 127.5f));
            feature.normalY = std::uint8_t(std::lround(127.5f - slope * dy / std::max(1.f, radius) * 127.5f));
            second[y * width + x] = feature;
            second[y * width + x].normalY = 255 - feature.normalY;
        }
    }
    const auto firstDepth = ws::ReconstructApertureHeight(first, width, height);
    const auto secondDepth = ws::ReconstructApertureHeight(second, width, height);
    test::Require(firstDepth[32 * width + 32] < firstDepth[0] - .2f, "Recessed pane depth was inverted");
    for (unsigned pixel = 0; pixel < first.size(); ++pixel)
    {
        test::Require(std::abs(firstDepth[pixel] - secondDepth[pixel]) < .02f,
                      "Normal-map Y convention changed reconstructed surface depth");
    }
    const auto context = ws::MakeApertureMaterialFeatures(first, seed, width, height, 1);
    test::Require(context[32 * width + 32][22] < context[0][22], "Packed context lost relative pane depth");
}
// Preserve translated clean enclosures while rejecting fragmented or perforated guesses.
void CheckAuthoredEnclosures()
{
    constexpr unsigned width = 96, height = 80;
    std::vector<std::uint8_t> mask(width * height);
    std::vector<ws::ApertureFeature> features(mask.size());
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            if (((x >= 8 && x < 40) || (x >= 48 && x < 80)) && y >= 13 && y < 69)
            {
                mask[y * width + x] = 255;
            }
            features[y * width + x].glow = (x + y) % 2 ? 0 : 255;
        }
    }
    constexpr unsigned featheredRelief = 5 | (8 << 8) | 65536;
    test::Require(ws::HasReliableApertureEvidence(mask, features, width, height, featheredRelief),
                  "Clean source-supported rectangular enclosures were replaced by learned guesses");
    for (unsigned y = 20; y < 60; ++y)
    {
        for (unsigned x = 15; x < 25; ++x)
        {
            mask[y * width + x] = 0;
        }
    }
    test::Require(!ws::HasReliableApertureEvidence(mask, features, width, height, featheredRelief),
                  "An opaque insert was ignored when assessing rectangular enclosure confidence");
    std::fill(mask.begin(), mask.end(), 255);
    test::Require(!ws::HasCompleteRectangularApertures(mask, width, height),
                  "A clipped full-atlas region was treated as an independently enclosed pane");
}
} // namespace

// Exercise real compute shaders and source-only geometry independently of training labels.
int main()
{
    return test::Run({{"immediate material decisions", [] { CheckMaterialDecisions(false); }},
                      {"deferred material decisions", [] { CheckMaterialDecisions(true); }},
                      {"integrated pane depth", CheckIntegratedDepth},
                      {"authored enclosure confidence", CheckAuthoredEnclosures}});
}
