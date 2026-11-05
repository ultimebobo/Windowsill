#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>

namespace ws
{
// Classify the actual loaded material, including replacers. No asset names or
// atlas coordinates belong here. Alpha is deliberately ignored: Skyrim also
// uses it for specularity and other material data on opaque windows.
inline constexpr const char* textureApertureSource = R"HLSL(
Texture2D<float4> Color : register(t0);
Texture2D<float4> Normals : register(t1);
Texture2D<float> CandidateMask : register(t2);
RWTexture2D<float> Mask : register(u0);
SamplerState PointClamp : register(s0);
cbuffer Options : register(b0)
{
    uint HasNormal;
    uint SRGB;
    uint Cleanup;
    uint Padding;
};

float3 Authored(float3 c)
{
    return SRGB ? lerp(c * 12.92, 1.055 * pow(max(c, 0), 1.0 / 2.4) - 0.055, step(0.0031308, c)) : c;
}

float3 At(float2 uv)
{
    return Authored(Color.SampleLevel(PointClamp, uv, 0).rgb);
}

float Light(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float NormalSlope(float2 uv, float2 axis)
{
    float2 n = Normals.SampleLevel(PointClamp, uv, 0).xy * 2 - 1;
    // Normal-map Y points up; texture V points down.
    return dot(n, float2(axis.x, -axis.y));
}

float SupportedSlope(float2 uv, float2 axis, float2 texel, float spacing, float threshold)
{
    float slope = NormalSlope(uv, axis);
    if (abs(slope) < threshold)
    {
        return 0;
    }
    float2 tangent = float2(-axis.y, axis.x) * texel * spacing;
    return (slope + NormalSlope(uv - tangent, axis) + NormalSlope(uv + tangent, axis) +
            NormalSlope(uv - tangent * 2, axis) + NormalSlope(uv + tangent * 2, axis)) /
           5;
}

float3 Pigment(float3 c)
{
    return c / max(0.01, max(c.r, max(c.g, c.b)));
}

bool BarCrossSection(float2 uv, float2 texel, float3 color, bool materialStrip, int radius, float spacing)
{
    const float2 axes[4] = {float2(1, 0), float2(0, 1), float2(0.70710678, 0.70710678),
                            float2(0.70710678, -0.70710678)};
    float threshold = materialStrip ? 0.35 : 0.5;
    [loop]
    for (int axis = 0; axis < 4; ++axis)
    {
        float2 direction = axes[axis];
        float left = 0;
        float right = 0;
        float2 leftUV = uv;
        float2 rightUV = uv;
        [loop]
        for (int r = 1; r <= radius; ++r)
        {
            if (abs(left) < threshold)
            {
                leftUV = uv - direction * r * texel;
                left = SupportedSlope(leftUV, direction, texel, spacing, threshold);
            }
            if (abs(right) < threshold)
            {
                rightUV = uv + direction * r * texel;
                right = SupportedSlope(rightUV, direction, texel, spacing, threshold);
            }
            // Stop at the first supported slopes instead of looking through a
            // recessed glass boundary for a more distant pair of metal edges.
            if (!materialStrip && (left > threshold || right < -threshold))
            {
                break;
            }
            if (abs(left) >= threshold && abs(right) >= threshold)
            {
                if (!materialStrip)
                {
                    return left < 0 && right > 0;
                }
                // A thin grooved strip can have inward bevels. Only enclose it when
                // its center and both edges share the same colored material.
                float3 pigment = Pigment(color);
                if (left * right < 0 && all(abs(Pigment(At(leftUV)) - pigment) < 0.25) &&
                    all(abs(Pigment(At(rightUV)) - pigment) < 0.25))
                {
                    return true;
                }
                break;
            }
        }
    }
    return false;
}

bool ConnectedOpening(uint2 pixel, uint2 dimensions)
{
    if (CandidateMask.Load(int3(pixel, 0)) < 0.5)
    {
        return false;
    }

    // A solid 9-by-9 patch already proves this is a substantial opening.
    // Avoid a component search for the majority of ordinary pane interiors.
    bool solid = true;
    [loop]
    for (int y = -4; y <= 4 && solid; ++y)
    {
        [loop]
        for (int x = -4; x <= 4; ++x)
        {
            int2 p = int2(pixel) + int2(x, y);
            if (any(p < 0) || any(p >= int2(dimensions)) || CandidateMask.Load(int3(p, 0)) < 0.5)
            {
                solid = false;
                break;
            }
        }
    }
    if (solid)
    {
        return true;
    }

    // Reject complete isolated clear islands, not individual pixels or thin
    // shapes. Even a one-pixel-wide connected opening survives once it grows
    // beyond this bounded search. Texture-edge openings are also retained.
    const uint maxIsolatedPixels = 64;
    const int2 neighbors[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    uint visited[64];
    visited[0] = pixel.y * dimensions.x + pixel.x;
    uint count = 1;
    // Discovery changes the queue length; traverse it dynamically.
    [loop]
    for (uint head = 0; head < count; ++head)
    {
        uint2 current = uint2(visited[head] % dimensions.x, visited[head] / dimensions.x);
        if (any(current == 0) || any(current + 1 == dimensions))
        {
            return true;
        }
        [loop]
        for (uint direction = 0; direction < 4; ++direction)
        {
            uint2 next = uint2(int2(current) + neighbors[direction]);
            if (CandidateMask.Load(int3(next, 0)) < 0.5)
            {
                continue;
            }
            uint key = next.y * dimensions.x + next.x;
            bool known = false;
            [loop]
            for (uint i = 0; i < count; ++i)
            {
                if (visited[i] == key)
                {
                    known = true;
                    break;
                }
            }
            if (!known)
            {
                if (count == maxIsolatedPixels)
                {
                    return true;
                }
                visited[count] = key;
                count += 1;
            }
        }
    }
    return false;
}

[numthreads(8, 8, 1)]
void MakeMask(uint3 id : SV_DispatchThreadID)
{
    uint w;
    uint h;
    Mask.GetDimensions(w, h);
    if (id.x >= w || id.y >= h)
    {
        return;
    }
    if (Cleanup)
    {
        Mask[id.xy] = ConnectedOpening(id.xy, uint2(w, h)) ? 1 : 0;
        return;
    }
    float2 uv = (id.xy + 0.5) / float2(w, h);
    // Classify pane regions, not individual flecks of diffuse/normal detail.
    // Work at mask resolution so replacers do not change the cleanup footprint.
    float2 texel = 1.0 / float2(w, h);
    float3 border = At(float2(0, 0));
    uint padding = 0;
    float3 c = 0;
    float3 materialColor = 0;
    float colorSquare = 0;
    uint warmSamples = 0;
    float2 meanNormal = 0;
    float normalSquare = 0;
    float2 materialNormal = 0;
    float3 normalProducts = 0;
    uint tiltedSamples = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            float2 p = uv + float2(x, y) * texel;
            float3 sample = At(p);
            c += sample;
            float3 materialSample = At(uv + float2(x, y) * texel * 2);
            materialColor += materialSample;
            colorSquare += dot(materialSample, materialSample);
            float sampleHigh = max(materialSample.r, max(materialSample.g, materialSample.b));
            warmSamples += min(materialSample.r, materialSample.g) - materialSample.b > sampleHigh * 0.025;
            padding += all(abs(sample - border) < 0.012) ? 1 : 0;
            if (HasNormal)
            {
                float2 n = Normals.SampleLevel(PointClamp, p, 0).xy * 2 - 1;
                meanNormal += n;
                normalSquare += dot(n, n);
                float2 detail = Normals.SampleLevel(PointClamp, uv + float2(x, y) * texel * 2, 0).xy * 2 - 1;
                materialNormal += detail;
                normalProducts += float3(detail.x * detail.x, detail.x * detail.y, detail.y * detail.y);
                tiltedSamples += length(n) >= 0.35;
            }
        }
    }
    c /= 25;
    materialColor /= 25;
    meanNormal /= 25;
    materialNormal /= 25;
    float value = Light(c);
    float high = max(c.r, max(c.g, c.b));
    float low = min(c.r, min(c.g, c.b));
    float chroma = (high - low) / max(high, 0.001);
    // Muted warm grain is structural material, even where a flat normal map
    // makes weathered wood look like glass. Keep uniform tinted glass and cool
    // or achromatic pane mottling; material alpha is still not an opacity label.
    float colorRoughness = sqrt(max(0, colorSquare / 25 - dot(materialColor, materialColor)));
    float materialHigh = max(materialColor.r, max(materialColor.g, materialColor.b));
    bool warmGrain = min(materialColor.r, materialColor.g) - materialColor.b > materialHigh * 0.025 &&
                     warmSamples >= 13 && colorRoughness > 0.015;
    float normalRoughness = sqrt(max(0, normalSquare / 25 - dot(meanNormal, meanNormal)));
    // Frosting varies in both tangent directions. A strip's bevel can also
    // have low mean slope, but its variation follows one dominant direction.
    // Use the nine-texel material footprint to see past compressed normal blocks.
    float3 covariance = normalProducts / 25 -
                        float3(materialNormal.x * materialNormal.x, materialNormal.x * materialNormal.y,
                               materialNormal.y * materialNormal.y);
    float detailVariance = max(0, covariance.x + covariance.z);
    float directional = length(float2(covariance.x - covariance.z, 2 * covariance.y));
    bool frosted = HasNormal && detailVariance > 0.02 * 0.02 && detailVariance < 0.32 * 0.32 &&
                   length(materialNormal) < 0.15 && directional < detailVariance * 0.9;
    float coverage = 1;
    // Keep coherent thin strokes that averaging alone would erase. Isolated
    // dark or tilted samples inside glass do not constitute a frame/lead line.
    float bend = length(meanNormal);
    bool darkStroke = false;
    bool darkMaterial = false;
    // Nearby contrast protects narrow leading. Wider context also protects
    // broad dark framing, but only across a pigment boundary or for deeply
    // dark material. This keeps ordinary shading within a tinted pane clear.
    float nearby = value;
    float materialNearby = value;
    const float2 contextAxes[8] = {float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1),
                                  float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, 1)};
    [unroll]
    for (int side = 0; side < 8; ++side)
    {
        float2 axis = contextAxes[side];
        [unroll]
        for (int scale = 0; scale < 3; ++scale)
        {
            float3 region = 0;
            float distance = scale == 0 ? 8 : scale == 1 ? 32 : 128;
            [unroll]
            for (int j = -2; j <= 2; ++j)
            {
                region += At(uv + (axis * distance + float2(-axis.y, axis.x) * j) * texel);
            }
            region /= 5;
            if (scale == 0 && side < 4)
            {
                nearby = max(nearby, Light(region));
            }
            else if (scale > 0 && (Light(materialColor) < 0.12 ||
                                  any(abs(Pigment(region) - Pigment(materialColor)) > 0.15)))
            {
                materialNearby = max(materialNearby, Light(region));
            }
        }
    }
    const int2 directions[8] = {int2(1, 0), int2(2, 1),  int2(1, 1),  int2(1, 2),
                                int2(0, 1), int2(-1, 2), int2(-1, 1), int2(-2, 1)};
    [unroll]
    for (int axis = 0; axis < 8; ++axis)
    {
        float2 direction = directions[axis];
        uint2 dark = 0;
        uint2 materialDark = 0;
        float2 leftNormal = 0;
        float2 rightNormal = 0;
        [unroll]
        for (int k = 1; k <= 4; ++k)
        {
            float2 a = uv - direction * k * texel;
            float2 b = uv + direction * k * texel;
            float2 light = float2(Light(At(a)), Light(At(b)));
            dark += light < nearby * 0.4;
            materialDark += light < materialNearby * 0.6;
            if (HasNormal)
            {
                leftNormal += Normals.SampleLevel(PointClamp, a, 0).xy * 2 - 1;
                rightNormal += Normals.SampleLevel(PointClamp, b, 0).xy * 2 - 1;
            }
        }
        darkStroke = darkStroke || all(dark >= 3);
        darkMaterial = darkMaterial || all(materialDark >= 3);
        bend = max(bend, min(length(leftNormal / 4), length(rightNormal / 4)));
    }
    float pointLight = Light(At(uv));
    coverage *= value >= 0.04 && (pointLight >= nearby * 0.6 || !darkStroke) &&
                (pointLight >= materialNearby * 0.6 || !darkMaterial);
    if (HasNormal)
    {
        // Grain and scratches vary around the pane normal. Sustained bevels
        // have a consistent direction; variance alone must not close the glass.
        float pointBend = length(Normals.SampleLevel(PointClamp, uv, 0).xy * 2 - 1);
        // Shallow bevels need broad support so a small stain or isolated
        // tilted normal retains the earlier glass-mottling behavior.
        coverage *= (bend < 0.55 || pointBend < 0.55) &&
                    (tiltedSamples < 20 || length(meanNormal) < 0.35 || pointBend < 0.35);
        // Normal evidence supports tinted glass continuously, including muted
        // colors between neutral and saturated. Hue alone is not a boundary.
        float neutral = chroma < 0.2;
        float smoothPane = length(meanNormal) < 0.32 && normalRoughness < 0.32;
        coverage *= max(neutral, smoothPane);
        // Opposing outward bevels enclose the complete raised metal bar,
        // including a flat bright center whose own normal looks like glass.
        if (coverage > 0 &&
            (BarCrossSection(uv, texel, c, false, 16, 2) || BarCrossSection(uv, texel, c, false, 4, 1) ||
             (chroma >= 0.2 && BarCrossSection(uv, texel, c, true, 8, 1))))
        {
            coverage = 0;
        }
    }
    else
    {
        // Without normal evidence, use a conservative neutral-glass selector.
        coverage *= chroma < 0.2;
    }
    coverage *= !warmGrain || frosted;
    // Atlas padding is often a repeated, non-black flat color. Recognize it
    // from the texture border, rather than assuming a particular background.
    // A uniform glass texture remains usable: require different interior color.
    uint same = 0;
    [unroll]
    for (uint k = 0; k < 8; ++k)
    {
        float2 p = k < 4 ? float2((k + 0.5) / 4, 0) : float2((k - 4 + 0.5) / 4, 1);
        same += all(abs(At(p) - border) < 0.012) ? 1 : 0;
    }
    uint different = 0;
    [unroll]
    for (uint j = 0; j < 4; ++j)
    {
        different += any(abs(At(float2((j % 2 + 0.5) / 2, (j / 2 + 0.5) / 2)) - border) > 0.04) ? 1 : 0;
    }
    if (same >= 6 && different > 0 && padding >= 13)
    {
        coverage = 0;
    }
    Mask[id.xy] = saturate(coverage);
}
)HLSL";

inline HRESULT CompileTextureAperture(ID3DBlob** code, ID3DBlob** errors)
{
    return D3DCompile(textureApertureSource, std::strlen(textureApertureSource),
                      "Windowsill texture aperture", nullptr, nullptr, "MakeMask", "cs_5_0",
                      D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, errors);
}

// Call only inside the renderer's isolated state, before setting draw state.
// The SRV's exposed mip and dimensions are respected, including streamed views.
inline HRESULT MakeTextureAperture(ID3D11Device* device, ID3D11DeviceContext* context,
                                   ID3D11ComputeShader* shader, ID3D11ShaderResourceView* diffuse,
                                   ID3D11ShaderResourceView* normal, bool srgb,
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
    ComPtr<ID3D11Resource> resource;
    diffuse->GetResource(&resource);
    ComPtr<ID3D11Texture2D> source;
    auto hr = resource.As(&source);
    if (FAILED(hr))
    {
        return hr;
    }
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const auto mip = std::min(view.Texture2D.MostDetailedMip, 31u);
    unsigned w = std::max(1u, desc.Width >> mip), h = std::max(1u, desc.Height >> mip);
    const float scale = std::min(1.f, 1024.f / std::max(w, h));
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
            return hr;
        }
        hr = device->CreateUnorderedAccessView(mask.texture.Get(), nullptr, &mask.target);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = device->CreateShaderResourceView(mask.texture.Get(), nullptr, &mask.view);
        if (FAILED(hr))
        {
            return hr;
        }
    }
    unsigned options[]{normal ? 1u : 0u, srgb ? 1u : 0u, 0, 0};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(options);
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{options, 0, 0};
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&cb, &init, &constants);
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
    context->CSSetShader(shader, nullptr, 0);
    auto* buffer = constants.Get();
    context->CSSetConstantBuffers(0, 1, &buffer);
    auto* point = sampler.Get();
    context->CSSetSamplers(0, 1, &point);
    ID3D11ShaderResourceView* inputs[]{diffuse, normal, nullptr};
    context->CSSetShaderResources(0, 3, inputs);
    for (unsigned stage = 0; stage < masks.size(); ++stage)
    {
        if (stage)
        {
            inputs[0] = inputs[1] = nullptr;
            inputs[2] = masks[0].view.Get();
            context->CSSetShaderResources(0, 3, inputs);
            options[2] = 1;
            context->UpdateSubresource(constants.Get(), 0, nullptr, options, 0, 0);
        }
        auto* uav = masks[stage].target.Get();
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
        uav = nullptr;
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    }
    inputs[0] = inputs[1] = inputs[2] = nullptr;
    context->CSSetShaderResources(0, 3, inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    *output = masks[1].view.Detach();
    return S_OK;
}
} // namespace ws
