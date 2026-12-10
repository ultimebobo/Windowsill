// Describe the exact captured scenery inputs without retaining additional engine or GPU owners.
#pragma once
#include "scene/SceneTypes.h"
#include <map>

namespace ws
{
// Select terrain, distant scenery, and large opaque surfaces without asset-name exceptions.
inline bool DiagnoseScenery(const Draw& draw)
{
    return !draw.water && (draw.landscape || draw.distant || (!draw.alphaBlend && draw.radius >= 1024));
}

// Describe the exposed pixels and backing allocation of a texture actually bound by the renderer.
inline std::string TextureDiagnostic(ID3D11ShaderResourceView* view)
{
    if (!view)
    {
        return "none";
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC exposed{};
    view->GetDesc(&exposed);
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (!resource || FAILED(resource.As(&texture)))
    {
        return fmt::format("dim={} fmt={}", static_cast<unsigned>(exposed.ViewDimension),
                           static_cast<unsigned>(exposed.Format));
    }
    D3D11_TEXTURE2D_DESC allocation{};
    texture->GetDesc(&allocation);
    return fmt::format("{}x{} mip={}/{} viewMips={} fmt={} dim={} usage={} bind={:X}", allocation.Width,
                       allocation.Height, exposed.Texture2D.MostDetailedMip, allocation.MipLevels,
                       exposed.Texture2D.MipLevels, static_cast<unsigned>(exposed.Format),
                       static_cast<unsigned>(exposed.ViewDimension), static_cast<unsigned>(allocation.Usage),
                       allocation.BindFlags);
}

// Log enough material and layout identity to distinguish landscape, mountain objects, and missing UVs.
inline std::string SceneryDiagnostic(const Draw& draw)
{
    D3D11_BUFFER_DESC vertices{}, indices{};
    if (draw.vertices)
    {
        draw.vertices->GetDesc(&vertices);
    }
    if (draw.indices)
    {
        draw.indices->GetDesc(&indices);
    }
    return fmt::format(
        "owner={:08X} shape=\"{}\" model=\"{}\" texture=\"{}\" feature={} flags={:016X} type={} "
        "land={} distant={} proxy={} rt={} desc={:016X} stride={} vertices={} indices={} "
        "uv={}:{} transform=({:.6g},{:.6g},{:.6g},{:.6g}) color={}:{} normal={}:{} landOffset={} "
        "center=({:.1f},{:.1f},{:.1f}) radius={:.1f} region=({:.1f},{:.1f},{:.1f},{:.1f}) "
        "vb={}/{} ib={}/{} diffuse=[{}] normalMap=[{}] noise=[{}] layers={} "
        "projected=({},{},{},{}) coatingTextures={}",
        draw.owner, draw.shape, draw.model, draw.texture, draw.materialFeature, draw.shaderFlags,
        draw.geometryType, draw.landscape, draw.distant, draw.objectLODProxy, draw.diffuseRenderTarget,
        draw.descriptor, draw.stride, draw.vertexCount, draw.count, draw.hasUV, draw.uvOffset,
        draw.uvTransform.x, draw.uvTransform.y, draw.uvTransform.z, draw.uvTransform.w, draw.hasColor,
        draw.colorOffset, draw.hasVertexNormal, draw.normalOffset, draw.landOffset, draw.center.x,
        draw.center.y, draw.center.z, draw.radius, draw.terrainLODRange.x, draw.terrainLODRange.y,
        draw.terrainLODRange.z, draw.terrainLODRange.w, vertices.ByteWidth,
        static_cast<unsigned>(vertices.Usage), indices.ByteWidth, static_cast<unsigned>(indices.Usage),
        TextureDiagnostic(draw.diffuse.Get()), TextureDiagnostic(draw.normal.Get()),
        TextureDiagnostic(draw.terrainNoise.Get()), draw.landscapeLayers ? draw.landscapeLayers->flags.y : 0,
        draw.projectedSurface ? draw.projectedSurface->parameters.x : 0,
        draw.projectedSurface ? draw.projectedSurface->parameters.z : 0,
        draw.projectedSurface ? draw.projectedSurface->parameters.w : 0,
        draw.projectedSurface ? draw.projectedSurface->tiling.z : 0,
        draw.projectedSurface
            ? std::count_if(draw.projectedSurface->textures.begin(), draw.projectedSurface->textures.end(),
                            [](const auto& texture) { return texture != nullptr; })
            : 0);
}

// Bound one diagnostic batch while prioritizing terrain and the largest distant or opaque surfaces.
inline void LogSceneryDiagnostics(std::string_view stage, std::vector<const Draw*> draws)
{
    std::erase_if(draws, [](const Draw* draw) { return !draw || !DiagnoseScenery(*draw); });
    std::map<std::int32_t, unsigned> features;
    for (const auto* draw : draws)
    {
        ++features[draw->materialFeature];
    }
    for (const auto& [feature, count] : features)
    {
        spdlog::info("Scenery {} feature {}: {} selected draws", stage, feature, count);
    }
    std::stable_sort(draws.begin(), draws.end(),
                     [](const Draw* first, const Draw* second)
                     {
                         if (first->landscape != second->landscape)
                         {
                             return first->landscape;
                         }
                         return first->radius > second->radius;
                     });
    const auto count = std::min<std::size_t>(draws.size(), 512);
    spdlog::info("Scenery {} details: {} of {} selected draws", stage, count, draws.size());
    for (std::size_t index = 0; index < count; ++index)
    {
        spdlog::info("Scenery {} {}: {}", stage, index, SceneryDiagnostic(*draws[index]));
    }
}
} // namespace ws
