// Bind captured surfaces independently of the aperture resources needed by room-window passes.
#include "rendering/DrawBindings.h"
#include "rendering/D3DHelpers.h"
#include "windows/TextureAperture.h"

namespace ws
{
// Bind the input layout, buffers, textures, and samplers used by a captured draw.
bool DrawBindings::Bind(const Draw& draw, DrawCoverage coverage)
{
    auto it = layouts.find(draw.descriptor);
    if (it == layouts.end())
    {
        const bool skinned = draw.skinOffset != 0;
        const D3D11_INPUT_ELEMENT_DESC elements[]{
            {"POSITION", 0, draw.fullPrecision ? DXGI_FORMAT_R32G32B32_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT,
             0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R16G16_FLOAT, 0, draw.hasUV ? draw.uvOffset : 0,
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, draw.hasColor ? draw.colorOffset : 0,
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, draw.hasVertexNormal ? draw.normalOffset : 0,
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R8G8B8A8_UNORM, 0, draw.landOffset, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R8G8B8A8_UNORM, 0, draw.landOffset ? draw.landOffset + 4 : 0,
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDWEIGHT", 0, DXGI_FORMAT_R16G16B16A16_FLOAT, 0, draw.skinOffset,
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, draw.skinOffset + 8,
             D3D11_INPUT_PER_VERTEX_DATA, 0}};
        auto* code = skinned ? gpu.skinnedCode.Get() : gpu.vertexCode.Get();
        ComPtr<ID3D11InputLayout> layout;
        if (FAILED(gpu.device->CreateInputLayout(elements, skinned ? 8 : 6, code->GetBufferPointer(),
                                                 code->GetBufferSize(), &layout)))
        {
            return false;
        }
        it = layouts.emplace(draw.descriptor, std::move(layout)).first;
    }
    gpu.context->IASetInputLayout(it->second.Get());
    UINT stride = draw.stride, offset = 0;
    auto* vb = draw.vertices.Get();
    gpu.context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    gpu.context->IASetIndexBuffer(draw.indices.Get(), DXGI_FORMAT_R16_UINT, 0);
    auto* texture = draw.diffuse.Get();
    gpu.context->PSSetShaderResources(0, 1, &texture);
    ID3D11ShaderResourceView* mask = nullptr;
    if (coverage == DrawCoverage::Aperture && draw.autoAperture)
    {
        const auto found = FindAutomaticAperture(draw);
        // Mapping supplies bounded geometry coverage when this mask is unavailable.
        if (!found || !*found)
        {
            return false;
        }
        mask = *found;
    }
    else if (coverage == DrawCoverage::Aperture && draw.aperture < settings.apertures.size() &&
             !settings.apertures[draw.aperture].glassOnly)
    {
        mask = ProfileAperture(draw.aperture);
        if (!mask)
        {
            return false;
        }
    }
    ID3D11ShaderResourceView* surfaces[]{mask, draw.normal.Get(), draw.environment.Get()};
    gpu.context->PSSetShaderResources(3, 3, surfaces);
    ID3D11ShaderResourceView* stainedGlass = nullptr;
    if (coverage == DrawCoverage::Aperture)
    {
        auto material = std::find_if(textureMasks.begin(), textureMasks.end(),
                                     [&](const auto& item) { return item.Matches(draw); });
        if (material == textureMasks.end())
        {
            // Estimated geometry can change the coverage mode while retaining the captured material.
            material = std::find_if(textureMasks.begin(), textureMasks.end(),
                                    [&](const auto& item) { return item.MatchesMaterial(draw); });
        }
        stainedGlass = material != textureMasks.end() ? material->stainedGlass.Get() : nullptr;
    }
    gpu.context->PSSetShaderResources(19, 1, &stainedGlass);
    auto* palette = draw.palette.Get();
    gpu.context->PSSetShaderResources(13, 1, &palette);
    auto* noise = draw.terrainNoise.Get();
    gpu.context->PSSetShaderResources(14, 1, &noise);
    auto* noiseSampler = gpu.samplers[3].Get();
    gpu.context->PSSetSamplers(5, 1, &noiseSampler);
    gpu.context->PSSetSamplers(6, 1, &noiseSampler);
    ID3D11ShaderResourceView* terrainTextures[12]{};
    if (draw.landscapeLayers && draw.landOffset)
    {
        for (unsigned index = 0; index < 6; ++index)
        {
            terrainTextures[index] = draw.landscapeLayers->diffuse[index].Get();
            terrainTextures[index + 6] = draw.landscapeLayers->normal[index].Get();
        }
    }
    gpu.context->PSSetShaderResources(20, 12, terrainTextures);
    ID3D11ShaderResourceView* coatingTextures[4]{};
    if (draw.projectedSurface)
    {
        for (unsigned index = 0; index < 4; ++index)
        {
            coatingTextures[index] = draw.projectedSurface->textures[index].Get();
        }
    }
    gpu.context->PSSetShaderResources(32, 4, coatingTextures);
    if (draw.water)
    {
        const auto& normals = draw.water->normals;
        ID3D11ShaderResourceView* water[]{normals[0].Get(), normals[1].Get(), normals[2].Get()};
        gpu.context->PSSetShaderResources(16, 3, water);
    }
    auto* sampler = gpu.samplers[draw.clampMode].Get();
    gpu.context->PSSetSamplers(0, 1, &sampler);
    auto* apertureSampler = gpu.apertureSamplers[draw.clampMode].Get();
    gpu.context->PSSetSamplers(3, 1, &apertureSampler);
    return true;
}
// Rasterize a manual mask once and share it with the palette classifier.
ID3D11ShaderResourceView* DrawBindings::ProfileAperture(unsigned index)
{
    auto it = masks.find(index);
    if (it == masks.end())
    {
        const auto size = std::min(settings.apertures[index].size, 2048u);
        const auto pixels = settings.apertures[index].Rasterize(size);
        D3D11_SUBRESOURCE_DATA data{pixels.data(), size, 0};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = size;
        desc.MipLevels = 1;
        desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8_UNORM;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> aperture;
        ComPtr<ID3D11ShaderResourceView> view;
        if (!Check(gpu.device->CreateTexture2D(&desc, &data, &aperture), "Aperture texture") ||
            !Check(gpu.device->CreateShaderResourceView(aperture.Get(), nullptr, &view), "Aperture SRV"))
        {
            return nullptr;
        }
        it = masks.emplace(index, std::move(view)).first;
    }
    return it->second.Get();
}

// Distinguish a pending material from a cached result, including failed generation.
std::optional<ID3D11ShaderResourceView*> DrawBindings::FindAutomaticAperture(const Draw& draw) const
{
    const auto found = std::find_if(textureMasks.begin(), textureMasks.end(),
                                    [&](const auto& item) { return item.Matches(draw); });
    if (found == textureMasks.end())
    {
        return std::nullopt;
    }
    return found->mask.Get();
}

// Prepare at most one new interior material and report whether it used this frame's budget.
bool DrawBindings::PrepareApertures(const std::vector<Draw>& panes)
{
    // Keep only resources used by this interior. Bound generation work to one
    // new material per Present; subsequent draws reuse its texture-space mask.
    std::erase_if(textureMasks,
                  [&](const auto& item)
                  {
                      return std::none_of(panes.begin(), panes.end(),
                                          [&](const Draw& pane) { return pane.hasUV && item.Matches(pane); });
                  });
    for (const auto& pane : panes)
    {
        if (pane.hasUV && !FindAutomaticAperture(pane))
        {
            TextureMask item{pane.diffuse,
                             pane.normal,
                             pane.apertureEnvironmentMask,
                             pane.apertureGlow,
                             pane.apertureMaterialMask,
                             {},
                             {},
                             pane.diffuseSRGB,
                             pane.autoAperture,
                             pane.aperture};
            HRESULT hr = S_FALSE;
            if (pane.autoAperture)
            {
                hr = MakeTextureAperture(gpu.device.Get(), gpu.context.Get(), gpu.apertureCS.Get(),
                                         pane.diffuse.Get(), pane.normal.Get(), pane.diffuseSRGB, &item.mask,
                                         gpu.apertureAtlasCS.Get(), pane.apertureEnvironmentMask.Get(),
                                         pane.apertureGlow.Get(), pane.apertureMaterialMask.Get());
            }
            if (FAILED(hr))
            {
                spdlog::warn("Texture aperture generation failed: {} ({:08X})", pane.texture,
                             static_cast<unsigned>(hr));
            }
            else if (pane.autoAperture && settings.diagnostics)
            {
                spdlog::info(
                    "Generated texture aperture: {} (environment mask {}, glow {}, material mask {})",
                    pane.texture, pane.apertureEnvironmentMask ? "available" : "absent",
                    pane.apertureGlow ? "available" : "absent",
                    pane.apertureMaterialMask ? "available" : "absent");
            }
            auto* classificationMask = item.mask.Get();
            if (!pane.autoAperture && pane.aperture < settings.apertures.size() &&
                !settings.apertures[pane.aperture].glassOnly)
            {
                classificationMask = ProfileAperture(pane.aperture);
            }
            const auto classified = MakeStainedGlassMaterial(
                gpu.device.Get(), gpu.context.Get(), gpu.stainedGlassCS.Get(), pane.diffuse.Get(),
                pane.diffuseSRGB, classificationMask, &item.stainedGlass);
            if (FAILED(classified))
            {
                spdlog::warn("Stained-glass classification failed: {} ({:08X})", pane.texture,
                             static_cast<unsigned>(classified));
            }
            textureMasks.push_back(std::move(item));
            return true;
        }
    }
    return false;
}
// Upload constants for the next draw.
bool DrawBindings::Upload(const RenderParams& params)
{
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(gpu.context->Map(gpu.constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        return false;
    }
    std::memcpy(mapped.pData, &params, sizeof(params));
    gpu.context->Unmap(gpu.constants.Get(), 0);
    return true;
}
// Bind the material and upload its placement, animation, and aperture mode.
bool DrawBindings::PrepareDraw(const Draw& draw, const Mat4& model, RenderParams& params,
                               double animationElapsed, DrawCoverage coverage, std::span<const Mat4> skin)
{
    if (!Bind(draw, coverage))
    {
        return false;
    }
    if (draw.skinOffset)
    {
        if (skin.empty() || skin.size() > maxSkinBones)
        {
            return false;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(gpu.context->Map(gpu.skinConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            return false;
        }
        std::memcpy(mapped.pData, skin.data(), skin.size_bytes());
        // Unused influences can still contain a palette index in the vertex buffer.
        std::memset(static_cast<std::byte*>(mapped.pData) + skin.size_bytes(), 0,
                    (maxSkinBones - skin.size()) * sizeof(Mat4));
        gpu.context->Unmap(gpu.skinConstants.Get(), 0);
        auto* constants = gpu.skinConstants.Get();
        gpu.context->VSSetConstantBuffers(1, 1, &constants);
    }
    gpu.context->VSSetShader(draw.skinOffset ? gpu.skinnedVS.Get() : gpu.vertex.Get(), nullptr, 0);
    params.model = model;
    params.viewport.w = draw.hasUV ? 1.0f : 0.0f;
    params.uvTransform = draw.uvTransform;
    params.surface = draw.surface;
    params.effect = draw.effect;
    params.tint = draw.tint;
    params.detail = draw.detail;
    params.landscapeLayers = draw.landscapeLayers && draw.landOffset ? draw.landscapeLayers->flags : Float4{};
    params.terrainLODWorld = draw.world;
    params.terrainLODRange = draw.landscape && draw.distant ? draw.terrainLODRange : Float4{};
    params.projectedParameters = draw.projectedSurface ? draw.projectedSurface->parameters : Float4{};
    params.projectedColor = draw.projectedSurface ? draw.projectedSurface->color : Float4{};
    params.projectedTiling = draw.projectedSurface ? draw.projectedSurface->tiling : Float4{};
    params.projectedFlags = draw.projectedSurface ? draw.projectedSurface->flags : Float4{};
    float apertureMode = 0;
    if (coverage == DrawCoverage::Aperture && draw.autoAperture)
    {
        apertureMode = 1;
    }
    else if (coverage == DrawCoverage::Aperture && draw.aperture < settings.apertures.size())
    {
        apertureMode = settings.apertures[draw.aperture].glassOnly ? 2.f : 1.f;
    }
    params.material = {draw.normal ? 1.f : 0.f, draw.environment ? 1.f : 0.f, apertureMode,
                       draw.diffuseSRGB ? 1.f : 0.f};
    params.quality.y = draw.hasColor ? 1.f : 0.f;
    ApplyEffectCurves(draw.animation, animationElapsed, params);
    return Upload(params);
}

// Bind water and advance its authored UV offsets from the snapshot phase.
bool DrawBindings::PrepareWater(const Draw& draw, const Mat4& model, RenderParams& params, double elapsed)
{
    const auto& water = draw.water->material;
    params.waterDeep = water.deep;
    params.waterShallow = water.shallow;
    params.waterReflection = water.reflection;
    params.waterLighting = water.lighting;
    params.waterLighting.w *= draw.hasColor ? 1.f : 0.f;
    params.waterDeep.w = water.useVertexUV && draw.hasUV ? 1.f : 0.f;
    params.waterLayers = WaterLayersAt(water, elapsed - draw.captureDelay);
    for (unsigned i = 0; i < params.waterLayers.size(); ++i)
    {
        if (!draw.water->normals[i])
        {
            params.waterLayers[i].y = 0;
        }
    }
    return PrepareDraw(draw, model, params, 0);
}
// Submit each retained index range.
void DrawBindings::DrawRanges(const Draw& draw)
{
    for (const auto& range : draw.ranges)
    {
        gpu.context->DrawIndexed(range.count, range.first, 0);
    }
}
// Translate a captured blend mode into a cached D3D11 state.
bool DrawBindings::BlendSurface(const Draw& draw)
{
    // NiAlphaProperty factor ordinals differ from D3D11_BLEND.
    static constexpr D3D11_BLEND factors[]{D3D11_BLEND_ONE,          D3D11_BLEND_ZERO,
                                           D3D11_BLEND_SRC_COLOR,    D3D11_BLEND_INV_SRC_COLOR,
                                           D3D11_BLEND_DEST_COLOR,   D3D11_BLEND_INV_DEST_COLOR,
                                           D3D11_BLEND_SRC_ALPHA,    D3D11_BLEND_INV_SRC_ALPHA,
                                           D3D11_BLEND_DEST_ALPHA,   D3D11_BLEND_INV_DEST_ALPHA,
                                           D3D11_BLEND_SRC_ALPHA_SAT};
    if (draw.sourceBlend >= std::size(factors) || draw.destinationBlend >= std::size(factors))
    {
        return false;
    }
    const unsigned key = draw.sourceBlend | (draw.destinationBlend << 4);
    auto it = surfaceBlends.find(key);
    if (it == surfaceBlends.end())
    {
        D3D11_BLEND_DESC desc{};
        auto& b = desc.RenderTarget[0];
        b.BlendEnable = true;
        b.RenderTargetWriteMask = 15;
        b.SrcBlend = factors[draw.sourceBlend];
        b.DestBlend = factors[draw.destinationBlend];
        b.BlendOp = D3D11_BLEND_OP_ADD;
        b.SrcBlendAlpha = D3D11_BLEND_ONE;
        b.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        ComPtr<ID3D11BlendState> state;
        if (!Check(gpu.device->CreateBlendState(&desc, &state), "Exterior transparency"))
        {
            return false;
        }
        it = surfaceBlends.emplace(key, std::move(state)).first;
    }
    gpu.context->OMSetBlendState(it->second.Get(), nullptr, 0xffffffff);
    return true;
}
} // namespace ws
