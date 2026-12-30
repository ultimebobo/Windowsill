// Generate bounded glass masks from diffuse and optional material maps.
#pragma once
#include "TextureApertureSource.h"
#include "TextureApertureBytecode.h"
#include "RectangularAperture.h"
#include "EdgeAperture.h"
#include "ApertureContour.h"
#include "ApertureMaterialModel.h"
#include "ApertureEvidence.h"
#include "core/IncrementalTask.h"
#include "core/LatestTaskWorker.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace ws
{
// Expose the same bounded evidence used by the renderer for independent offline analysis.
struct ApertureAnalysis
{
    unsigned width = 0, height = 0, sourceFlags = 0;
    std::vector<ApertureFeature> features;
};
inline constexpr char textureApertureShaderTarget[] = "cs_5_0";
inline constexpr unsigned textureApertureShaderFlags =
    D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;

// Compile the detector shared by the renderer and offline DDS helper.
inline HRESULT CompileTextureAperture(ID3DBlob** code, ID3DBlob** errors, const char* entry = "MakeMask")
{
    return D3DCompile(textureApertureSource, sizeof(textureApertureSource), "TextureAperture.hlsl", nullptr,
                      nullptr, entry, textureApertureShaderTarget, textureApertureShaderFlags, 0, code,
                      errors);
}

// Create the feature shader from build-time bytecode without blocking first use on compilation.
inline HRESULT CreateApertureFeatureShader(ID3D11Device* device, ID3D11ComputeShader** shader)
{
    *shader = nullptr;
    return device->CreateComputeShader(aperture_bytecode::CaptureApertureFeatures,
                                       sizeof(aperture_bytecode::CaptureApertureFeatures), nullptr, shader);
}

// Stage any evidence texture, leaving the render thread free while the GPU fills it.
template <class ReadPixels>
IncrementalTask ReadApertureTexture(ID3D11Device* device, ID3D11DeviceContext* context,
                                    ID3D11Texture2D* texture, bool background,
                                    ReadPixels readPixels, HRESULT& result)
{
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = description.MiscFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    result = device->CreateTexture2D(&description, nullptr, &staging);
    if (FAILED(result))
    {
        co_return;
    }
    context->CopyResource(staging.Get(), texture);
    // Runtime aperture work yields before reading, so the recorded copy is submitted first.
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate = context;
    if (context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
    {
        device->GetImmediateContext(immediate.ReleaseAndGetAddressOf());
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (background)
    {
        do
        {
            co_await IncrementalTask::Pause{};
            result = immediate->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        } while (result == DXGI_ERROR_WAS_STILL_DRAWING);
    }
    else
    {
        result = immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    }
    if (FAILED(result))
    {
        co_return;
    }
    try
    {
        readPixels(description, mapped);
    }
    catch (...)
    {
        immediate->Unmap(staging.Get(), 0);
        throw;
    }
    immediate->Unmap(staging.Get(), 0);
}

// Copy a bounded binary mask out of its padded staging rows.
inline IncrementalTask ReadAperturePixels(ID3D11Device* device, ID3D11DeviceContext* context,
                                           ID3D11Texture2D* texture, bool background,
                                           std::vector<std::uint8_t>& pixels, HRESULT& result)
{
    co_await ReadApertureTexture(
        device, context, texture, background,
        [&pixels](const D3D11_TEXTURE2D_DESC& size, const D3D11_MAPPED_SUBRESOURCE& mapped)
        {
            pixels.resize(std::size_t(size.Width) * size.Height);
            for (unsigned row = 0; row < size.Height; ++row)
            {
                std::memcpy(pixels.data() + std::size_t(row) * size.Width,
                            static_cast<const std::uint8_t*>(mapped.pData) + std::size_t(row) * mapped.RowPitch,
                            size.Width);
            }
        },
        result);
}

// Fit and classify on the CPU worker in game. Offline callers run the same operation inline.
template <class Work, class Result>
IncrementalTask AnalyzeAperture(LatestTaskWorker* worker, Work work, Result& result)
{
    if (!worker)
    {
        result = work();
        co_return;
    }
    auto completed = worker->Submit(std::move(work));
    do
    {
        co_await IncrementalTask::Pause{};
    } while (completed.wait_for(std::chrono::seconds(0)) != std::future_status::ready);
    result = completed.get();
}

// Cache one GPU palette decision per loaded window material, respecting its exposed mip and color space.
// Run only in isolated renderer state, before binding graphics resources.
inline HRESULT MakeStainedGlassMaterial(ID3D11Device* device, ID3D11DeviceContext* context,
                                        ID3D11ComputeShader* shader, ID3D11ShaderResourceView* diffuse,
                                        bool srgb, ID3D11ShaderResourceView* aperture,
                                        ID3D11ShaderResourceView** output)
{
    using Microsoft::WRL::ComPtr;
    *output = nullptr;
    if (!diffuse || !shader)
    {
        return E_INVALIDARG;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    diffuse->GetDesc(&view);
    if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        return E_INVALIDARG;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R32_UINT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11UnorderedAccessView> target;
    ComPtr<ID3D11ShaderResourceView> result;
    HRESULT hr;
    if (FAILED(hr = device->CreateTexture2D(&desc, nullptr, &texture)) ||
        FAILED(hr = device->CreateUnorderedAccessView(texture.Get(), nullptr, &target)) ||
        FAILED(hr = device->CreateShaderResourceView(texture.Get(), nullptr, &result)))
    {
        return hr;
    }
    const unsigned options[]{0, srgb ? 1u : 0u, aperture ? 1u : 0u, 0};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(options);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{options, 0, 0};
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&cb, &initial, &constants);
    if (FAILED(hr))
    {
        return hr;
    }
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    hr = device->CreateSamplerState(&sampling, &sampler);
    if (FAILED(hr))
    {
        return hr;
    }
    auto* buffer = constants.Get();
    auto* samplingState = sampler.Get();
    auto* destination = target.Get();
    ID3D11ShaderResourceView* inputs[]{diffuse, nullptr, aperture};
    context->CSSetConstantBuffers(0, 1, &buffer);
    context->CSSetSamplers(0, 1, &samplingState);
    context->CSSetShaderResources(0, 3, inputs);
    context->CSSetUnorderedAccessViews(1, 1, &destination, nullptr);
    context->CSSetShader(shader, nullptr, 0);
    context->Dispatch(1, 1, 1);
    destination = nullptr;
    context->CSSetUnorderedAccessViews(1, 1, &destination, nullptr);
    std::fill(std::begin(inputs), std::end(inputs), nullptr);
    context->CSSetShaderResources(0, 3, inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    *output = result.Detach();
    return S_OK;
}

// Read material evidence and upload the fitted contour after CPU analysis finishes.
inline IncrementalTask RefineTextureApertureEdgesIncrementally(ID3D11Device* device, ID3D11DeviceContext* context,
                                          ID3D11Texture2D* texture, ID3D11ShaderResourceView* diffuse,
                                          ID3D11ShaderResourceView* normal, bool repeatedPaneEvidence,
                                          ID3D11ShaderResourceView* environmentMask,
                                          ID3D11ShaderResourceView* glow,
                                          ID3D11ShaderResourceView* materialMask,
                                          ID3D11ShaderResourceView* atlasEvidence, ApertureAnalysis* analysis,
                                          ID3D11ComputeShader* captureShader, LatestTaskWorker* worker,
                                          ID3D11Buffer* constants, ID3D11SamplerState* point,
                                          ID3D11SamplerState* linear, HRESULT& result)
{
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    std::vector<std::uint8_t> pixels;
    co_await ReadAperturePixels(device, context, texture, worker != nullptr, pixels, result);
    if (FAILED(result))
    {
        co_return;
    }
    bool prefitChanged = false;
    if (!analysis)
    {
        // The standalone offline contour fitter can skip feature capture for a simple mask.
        prefitChanged =
            repeatedPaneEvidence && RegularizeRectangularApertures(pixels, desc.Width, desc.Height);
        if (!NeedsApertureEdgeEvidence(pixels, desc.Width, desc.Height))
        {
            if (prefitChanged)
            {
                context->UpdateSubresource(texture, 0, nullptr, pixels.data(), desc.Width, 0);
            }
            result = prefitChanged ? S_OK : S_FALSE;
            co_return;
        }
    }
    auto featureDesc = desc;
    featureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    featureDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 4> featureTextures;
    std::array<Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>, 4> featureTargets;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> featureShader;
    if (captureShader)
    {
        featureShader = captureShader;
    }
    else if (FAILED(result = CreateApertureFeatureShader(device, &featureShader)))
    {
        co_return;
    }
    for (unsigned field = 0; field < featureTextures.size(); ++field)
    {
        if (FAILED(result = device->CreateTexture2D(&featureDesc, nullptr, &featureTextures[field])) ||
            FAILED(result = device->CreateUnorderedAccessView(featureTextures[field].Get(), nullptr,
                                                          &featureTargets[field])))
        {
            co_return;
        }
    }
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> seedView;
    if (FAILED(result = device->CreateShaderResourceView(texture, nullptr, &seedView)))
    {
        co_return;
    }
    ID3D11ShaderResourceView* sources[]{diffuse,       normal, seedView.Get(), environmentMask,
                                        atlasEvidence, glow,   materialMask};
    ID3D11UnorderedAccessView* destinations[]{featureTargets[0].Get(), featureTargets[1].Get(),
                                              featureTargets[2].Get(), featureTargets[3].Get()};
    if (constants)
    {
        ID3D11SamplerState* samplers[]{point, linear};
        context->CSSetConstantBuffers(0, 1, &constants);
        context->CSSetSamplers(0, 2, samplers);
    }
    context->CSSetShaderResources(0, 7, sources);
    context->CSSetUnorderedAccessViews(2, 4, destinations, nullptr);
    context->CSSetShader(featureShader.Get(), nullptr, 0);
    context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
    std::fill(std::begin(destinations), std::end(destinations), nullptr);
    context->CSSetUnorderedAccessViews(2, 4, destinations, nullptr);
    std::fill(std::begin(sources), std::end(sources), nullptr);
    context->CSSetShaderResources(0, 7, sources);
    context->CSSetShader(nullptr, nullptr, 0);
    std::vector<ApertureFeature> features(pixels.size());
    static_assert(sizeof(ApertureFeature) == 16);
    for (unsigned field = 0; field < featureTextures.size(); ++field)
    {
        // Copy one interleaved feature field out of pitched texture memory.
        const auto readField = [field, &features](const D3D11_TEXTURE2D_DESC& size,
                                                  const D3D11_MAPPED_SUBRESOURCE& mapped)
        {
            for (unsigned row = 0; row < size.Height; ++row)
            {
                const auto* source = static_cast<const std::uint8_t*>(mapped.pData) +
                                     std::size_t(row) * mapped.RowPitch;
                auto* destination = reinterpret_cast<std::uint8_t*>(features.data() +
                                                                    std::size_t(row) * size.Width) + field * 4;
                for (unsigned column = 0; column < size.Width; ++column)
                {
                    std::memcpy(destination + column * sizeof(ApertureFeature), source + column * 4, 4);
                }
            }
        };
        co_await ReadApertureTexture(device, context, featureTextures[field].Get(), worker != nullptr,
                                    readField, result);
        if (FAILED(result))
        {
            co_return;
        }
    }
    struct Contour
    {
        std::vector<std::uint8_t> pixels;
        std::vector<ApertureFeature> features;
        bool changed;
    };
    // Transfer only copied pixels, so leaving the room cannot invalidate the worker's inputs.
    auto fit = [pixels = std::move(pixels), features = std::move(features), width = desc.Width,
                height = desc.Height, repeatedPaneEvidence = analysis && repeatedPaneEvidence, prefitChanged]() mutable
    {
        bool changed = (repeatedPaneEvidence && RegularizeRectangularApertures(pixels, width, height)) ||
                       prefitChanged;
        changed = CompleteEdgeBoundedApertures(pixels, features, width, height) || changed;
        changed = FitApertureContours(pixels, width, height, features) || changed;
        return Contour{std::move(pixels), std::move(features), changed};
    };
    Contour contour{};
    co_await AnalyzeAperture(worker, std::move(fit), contour);
    if (analysis)
    {
        analysis->width = desc.Width;
        analysis->height = desc.Height;
        analysis->sourceFlags =
            (normal ? 1u : 0u) | (environmentMask ? 2u : 0u) | (glow ? 4u : 0u) | (materialMask ? 8u : 0u);
        analysis->features = std::move(contour.features);
    }
    if (contour.changed)
    {
        context->UpdateSubresource(texture, 0, nullptr, contour.pixels.data(), desc.Width, 0);
    }
    result = contour.changed ? S_OK : S_FALSE;
}

// Run offline contour fitting with the caller's compute constants and samplers.
inline HRESULT RefineTextureApertureEdges(ID3D11Device* device, ID3D11DeviceContext* context,
                                         ID3D11Texture2D* texture, ID3D11ShaderResourceView* diffuse,
                                         ID3D11ShaderResourceView* normal, bool repeatedPaneEvidence,
                                         ID3D11ShaderResourceView* environmentMask, ID3D11ShaderResourceView* glow,
                                         ID3D11ShaderResourceView* materialMask, ID3D11ShaderResourceView* atlasEvidence,
                                         ApertureAnalysis* analysis, ID3D11ComputeShader* captureShader = nullptr)
{
    HRESULT result = E_FAIL;
    auto task = RefineTextureApertureEdgesIncrementally(
        device, context, texture, diffuse, normal, repeatedPaneEvidence, environmentMask, glow, materialMask,
        atlasEvidence, analysis, captureShader, nullptr, nullptr, nullptr, nullptr, result);
    task.Resume();
    return result;
}

// Call only inside the renderer's isolated state, before setting draw state.
// The SRV's exposed mip and dimensions are respected, including streamed views.
inline IncrementalTask MakeTextureApertureIncrementally(ID3D11Device* device, ID3D11DeviceContext* context,
                                   ID3D11ComputeShader* shader, ID3D11ShaderResourceView* diffuse,
                                   ID3D11ShaderResourceView* normal, bool srgb,
                                   ID3D11ShaderResourceView** output, ID3D11ComputeShader* atlasClassifier,
                                   ID3D11ShaderResourceView* environmentMask,
                                   ID3D11ShaderResourceView* glow,
                                   ID3D11ShaderResourceView* materialMask,
                                   ApertureAnalysis* analysis,
                                   ID3D11ComputeShader* captureShader, LatestTaskWorker* worker,
                                   HRESULT& hr)
{
    using Microsoft::WRL::ComPtr;
    *output = nullptr;
    if (!diffuse || !shader || !atlasClassifier)
    {
        hr = E_INVALIDARG;
        co_return;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    diffuse->GetDesc(&view);
    if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        hr = E_INVALIDARG;
        co_return;
    }
    ComPtr<ID3D11Resource> resource;
    diffuse->GetResource(&resource);
    ComPtr<ID3D11Texture2D> source;
    hr = resource.As(&source);
    if (FAILED(hr))
    {
        co_return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const auto mip = std::min(view.Texture2D.MostDetailedMip, 31u);
    unsigned w = std::max(1u, desc.Width >> mip), h = std::max(1u, desc.Height >> mip);
    // Spend the bounded texel budget across both dimensions. Tall atlases can
    // retain narrow leading without allocating more than a square atlas.
    const double scale = std::min(1.0, 1024.0 / std::sqrt(static_cast<double>(w) * h));
    desc = {};
    desc.Width = std::max(1u, static_cast<unsigned>(w * scale));
    desc.Height = std::max(1u, static_cast<unsigned>(h * scale));
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    struct MaskTarget
    {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11UnorderedAccessView> target;
        ComPtr<ID3D11ShaderResourceView> view;
    };
    std::array<MaskTarget, 2> masks;
    for (auto& mask : masks)
    {
        hr = device->CreateTexture2D(&desc, nullptr, &mask.texture);
        if (FAILED(hr))
        {
            co_return;
        }
        hr = device->CreateUnorderedAccessView(mask.texture.Get(), nullptr, &mask.target);
        if (FAILED(hr))
        {
            co_return;
        }
        hr = device->CreateShaderResourceView(mask.texture.Get(), nullptr, &mask.view);
        if (FAILED(hr))
        {
            co_return;
        }
    }
    ComPtr<ID3D11ShaderResourceView> evidence;
    ComPtr<ID3D11UnorderedAccessView> decision;
    auto evidenceDesc = desc;
    evidenceDesc.Width = evidenceDesc.Height = 1;
    evidenceDesc.Format = DXGI_FORMAT_R32_UINT;
    ComPtr<ID3D11Texture2D> atlasDecision;
    if (FAILED(hr = device->CreateTexture2D(&evidenceDesc, nullptr, &atlasDecision)) ||
        FAILED(hr = device->CreateShaderResourceView(atlasDecision.Get(), nullptr, &evidence)) ||
        FAILED(hr = device->CreateUnorderedAccessView(atlasDecision.Get(), nullptr, &decision)))
    {
        co_return;
    }
    const unsigned companionFlags = (environmentMask ? 1u : 0u) | (glow ? 2u : 0u) | (materialMask ? 4u : 0u);
    unsigned options[]{normal ? 1u : 0u, srgb ? 1u : 0u, 0, companionFlags};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(options);
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{options, 0, 0};
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&cb, &init, &constants);
    if (FAILED(hr))
    {
        co_return;
    }
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    hr = device->CreateSamplerState(&sampling, &sampler);
    if (FAILED(hr))
    {
        co_return;
    }
    ComPtr<ID3D11SamplerState> linearSampler;
    if (materialMask)
    {
        sampling.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        hr = device->CreateSamplerState(&sampling, &linearSampler);
        if (FAILED(hr))
        {
            co_return;
        }
    }
    auto* buffer = constants.Get();
    context->CSSetConstantBuffers(0, 1, &buffer);
    ID3D11SamplerState* samplers[]{sampler.Get(), linearSampler.Get()};
    context->CSSetSamplers(0, 2, samplers);
    ID3D11ShaderResourceView* inputs[]{diffuse, normal, nullptr,     environmentMask,
                                       nullptr, glow,   materialMask};
    context->CSSetShaderResources(0, static_cast<UINT>(std::size(inputs)), inputs);
    context->CSSetShader(atlasClassifier, nullptr, 0);
    auto* target = decision.Get();
    context->CSSetUnorderedAccessViews(1, 1, &target, nullptr);
    context->Dispatch(1, 1, 1);
    target = nullptr;
    context->CSSetUnorderedAccessViews(1, 1, &target, nullptr);
    inputs[4] = evidence.Get();
    // Reuse the targets for classification, repair, smoothing, connectivity, and isolated-pixel removal.
    constexpr unsigned stages = 5;
    for (unsigned stage = 0; stage < stages; ++stage)
    {
        if (stage)
        {
            if (worker)
            {
                co_await IncrementalTask::Pause{};
            }
            inputs[0] = inputs[1] = inputs[3] = inputs[5] = inputs[6] = nullptr;
            inputs[2] = masks[(stage - 1) % masks.size()].view.Get();
            options[2] = stage;
            context->UpdateSubresource(constants.Get(), 0, nullptr, options, 0, 0);
        }
        context->CSSetConstantBuffers(0, 1, &buffer);
        context->CSSetSamplers(0, 2, samplers);
        context->CSSetShaderResources(0, static_cast<UINT>(std::size(inputs)), inputs);
        context->CSSetShader(shader, nullptr, 0);
        auto* uav = masks[stage % masks.size()].target.Get();
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
        uav = nullptr;
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    }
    std::fill(std::begin(inputs), std::end(inputs), nullptr);
    context->CSSetShaderResources(0, static_cast<UINT>(std::size(inputs)), inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    ApertureAnalysis runtimeEvidence;
    auto* capturedEvidence = analysis ? analysis : &runtimeEvidence;
    co_await RefineTextureApertureEdgesIncrementally(
        device, context, masks[(stages - 1) % masks.size()].texture.Get(), diffuse, normal, normal && glow,
        environmentMask, glow, materialMask, evidence.Get(), capturedEvidence, captureShader, worker,
        constants.Get(), sampler.Get(), linearSampler.Get(), hr);
    if (FAILED(hr))
    {
        co_return;
    }
    // A resumed stage must bind everything it uses. The engine owns the context between frames.
    const auto bindCleanup = [&]
    {
        context->CSSetConstantBuffers(0, 1, &buffer);
        context->CSSetSamplers(0, 2, samplers);
        context->CSSetShader(shader, nullptr, 0);
        inputs[4] = evidence.Get();
    };
    // Repair fitted edges and prune detached pixels in the same order as the initial mask.
    const auto clean = [&](unsigned sourceMask)
    {
        bindCleanup();
        for (unsigned stage = 3; stage < stages; ++stage)
        {
            const unsigned destinationMask = 1 - sourceMask;
            inputs[2] = masks[sourceMask].view.Get();
            context->CSSetShaderResources(0, unsigned(std::size(inputs)), inputs);
            options[2] = stage;
            context->UpdateSubresource(constants.Get(), 0, nullptr, options, 0, 0);
            auto* destination = masks[destinationMask].target.Get();
            context->CSSetUnorderedAccessViews(0, 1, &destination, nullptr);
            context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
            destination = nullptr;
            context->CSSetUnorderedAccessViews(0, 1, &destination, nullptr);
            sourceMask = destinationMask;
        }
        std::fill(std::begin(inputs), std::end(inputs), nullptr);
        context->CSSetShaderResources(0, unsigned(std::size(inputs)), inputs);
        context->CSSetShader(nullptr, nullptr, 0);
    };
    constexpr unsigned seedMask = (stages - 1) % 2;
    if (hr == S_OK)
    {
        clean(seedMask);
    }
    unsigned decisionCode = 0;
    // Keep the atlas decision alongside the copied source evidence.
    const auto readDecision = [&decisionCode](const D3D11_TEXTURE2D_DESC&, const D3D11_MAPPED_SUBRESOURCE& mapped)
    {
        std::memcpy(&decisionCode, mapped.pData, sizeof(decisionCode));
    };
    co_await ReadApertureTexture(device, context, atlasDecision.Get(), worker != nullptr, readDecision, hr);
    if (FAILED(hr))
    {
        co_return;
    }
    capturedEvidence->sourceFlags |= (decisionCode & 0x1ff) << 8;
    // Small source images lack the spatial support represented by the training corpus.
    if (!analysis && std::min(desc.Width, desc.Height) >= 256)
    {
        std::vector<std::uint8_t> seedPixels;
        co_await ReadAperturePixels(device, context, masks[seedMask].texture.Get(), worker != nullptr,
                                   seedPixels, hr);
        if (FAILED(hr))
        {
            co_return;
        }
        struct MaterialEvidence
        {
            std::vector<ApertureFeature> features;
            std::vector<ApertureDescriptor> descriptors;
        };
        // Build the learned classifier inputs only when the source and initial mask justify them.
        auto describe = [features = std::move(runtimeEvidence.features), seedPixels = std::move(seedPixels),
                         width = desc.Width, height = desc.Height, flags = runtimeEvidence.sourceFlags]() mutable
        {
            const bool variedSource =
                !features.empty() &&
                std::any_of(features.begin(), features.end(), [&](const ApertureFeature& feature)
                            {
                                const auto& first = features.front();
                                return feature.red != first.red || feature.green != first.green ||
                                       feature.blue != first.blue || feature.normalX != first.normalX ||
                                       feature.normalY != first.normalY || feature.hint != first.hint;
                            });
            std::vector<ApertureDescriptor> descriptors;
            if (variedSource && !HasReliableApertureEvidence(seedPixels, features, width, height, flags))
            {
                descriptors = MakeApertureMaterialFeatures(features, seedPixels, width, height, flags);
            }
            return MaterialEvidence{std::move(features), std::move(descriptors)};
        };
        MaterialEvidence material;
        co_await AnalyzeAperture(worker, std::move(describe), material);
        if (!material.descriptors.empty())
        {
            co_await MakeApertureMaterialMaskIncrementally(device, context, material.descriptors,
                                                           desc.Width, desc.Height, masks[1].target.Get(),
                                                           worker != nullptr, hr);
            if (FAILED(hr))
            {
                co_return;
            }
            material.descriptors = {};
            std::vector<std::uint8_t> pixels;
            co_await ReadAperturePixels(device, context, masks[1].texture.Get(), worker != nullptr, pixels, hr);
            if (FAILED(hr))
            {
                co_return;
            }
            // Return only an altered mask for upload. The classifier output stays on the GPU otherwise.
            auto fit = [pixels = std::move(pixels), features = std::move(material.features), width = desc.Width,
                        height = desc.Height]() mutable -> std::vector<std::uint8_t>
            {
                if (FitApertureContours(pixels, width, height, features))
                {
                    return std::move(pixels);
                }
                return {};
            };
            std::vector<std::uint8_t> fitted;
            co_await AnalyzeAperture(worker, std::move(fit), fitted);
            if (!fitted.empty())
            {
                context->UpdateSubresource(masks[1].texture.Get(), 0, nullptr, fitted.data(), desc.Width, 0);
            }
            clean(1);
            *output = masks[1].view.Detach();
            hr = S_OK;
            co_return;
        }
    }
    *output = masks[seedMask].view.Detach();
    hr = S_OK;
}

// Run the runtime detector synchronously on an offline tool or fixture's own context.
inline HRESULT MakeTextureAperture(ID3D11Device* device, ID3D11DeviceContext* context,
                                   ID3D11ComputeShader* shader, ID3D11ShaderResourceView* diffuse,
                                   ID3D11ShaderResourceView* normal, bool srgb,
                                   ID3D11ShaderResourceView** output, ID3D11ComputeShader* atlasClassifier,
                                   ID3D11ShaderResourceView* environmentMask = nullptr,
                                   ID3D11ShaderResourceView* glow = nullptr,
                                   ID3D11ShaderResourceView* materialMask = nullptr,
                                   ApertureAnalysis* analysis = nullptr,
                                   ID3D11ComputeShader* captureShader = nullptr)
{
    HRESULT result = E_FAIL;
    auto task = MakeTextureApertureIncrementally(device, context, shader, diffuse, normal, srgb, output,
                                                  atlasClassifier, environmentMask, glow, materialMask,
                                                  analysis, captureShader, nullptr, result);
    task.Resume();
    return result;
}
} // namespace ws
