// Preserve bounded GPU inputs from one window frame for reproduction without a running game.
#pragma once
#include "rendering/RenderDevice.h"
#include "scene/SceneryDiagnostics.h"
#include <span>

namespace ws
{
// Store tagged, length-prefixed records; all integers and D3D descriptors use Windows little endian.
class SceneryReplay
{
  public:
    // Reserve a small initial allocation while enforcing a hard total capture limit.
    explicit SceneryReplay(std::size_t maximumBytes = 192u * 1024 * 1024) : maximumBytes(maximumBytes)
    {
        bytes = "WSREPLAY";
        const std::uint32_t version = 1;
        Append(bytes, version);
        const auto schema =
            fmt::format("paramsBytes {}\nmodel {}\nview {}\ninverseView {}\nskyBasis {}\nuvTransform {}\n"
                        "camera {}\nquality {}\nmaterial {}\nsurface {}\ndetail {}\nterrainLODWorld "
                        "{}\nterrainLODRange {}\n",
                        sizeof(RenderParams), offsetof(RenderParams, model), offsetof(RenderParams, view),
                        offsetof(RenderParams, inverseView), offsetof(RenderParams, skyBasis),
                        offsetof(RenderParams, uvTransform), offsetof(RenderParams, camera),
                        offsetof(RenderParams, quality), offsetof(RenderParams, material),
                        offsetof(RenderParams, surface), offsetof(RenderParams, detail),
                        offsetof(RenderParams, terrainLODWorld), offsetof(RenderParams, terrainLODRange));
        Add("SCHM", schema);
    }

    // Read a retained draw's actual GPU allocations and the constants uploaded for this window.
    void Capture(RenderDevice& gpu, const Draw& draw, const RenderParams& params, unsigned window)
    {
        if (!DiagnoseScenery(draw) || draw.skinOffset || bytes.size() >= maximumBytes)
        {
            return;
        }
        const unsigned vertexBuffer = Buffer(gpu, draw.vertices.Get());
        const unsigned indexBuffer = Buffer(gpu, draw.indices.Get());
        const unsigned diffuse = Texture(gpu, draw.diffuse.Get());
        const unsigned normal = Texture(gpu, draw.normal.Get());
        const unsigned noise = Texture(gpu, draw.terrainNoise.Get());
        const unsigned originalVertices = Buffer(gpu, draw.probeVertices.Get());
        const unsigned originalIndices = Buffer(gpu, draw.probeIndices.Get());
        if (!vertexBuffer || !indexBuffer || !diffuse)
        {
            return;
        }
        if (draw.landscapeLayers && draw.landOffset)
        {
            std::string layers;
            Append(layers, vertexBuffer);
            for (const auto& layer : draw.landscapeLayers->diffuse)
            {
                Append(layers, Texture(gpu, layer.Get()));
            }
            for (const auto& layer : draw.landscapeLayers->normal)
            {
                Append(layers, Texture(gpu, layer.Get()));
            }
            Append(layers, draw.landscapeLayers->flags);
            Add("LAND", layers);
        }
        if (draw.projectedSurface)
        {
            std::string coating;
            Append(coating, vertexBuffer);
            for (const auto& texture : draw.projectedSurface->textures)
            {
                Append(coating, Texture(gpu, texture.Get()));
            }
            Add("PROJ", coating);
        }
        std::string record;
        Append(record, window);
        Append(record, vertexBuffer);
        Append(record, indexBuffer);
        Append(record, diffuse);
        Append(record, normal);
        Append(record, noise);
        Append(record, draw.descriptor);
        const unsigned layout[]{draw.stride,       draw.uvOffset,        draw.colorOffset,
                                draw.normalOffset, draw.landOffset,      draw.vertexCount,
                                draw.count,        draw.clampMode,       draw.hasUV,
                                draw.hasColor,     draw.hasVertexNormal, draw.fullPrecision,
                                draw.distant,      draw.landscape,       draw.cullExteriorBackFaces};
        record.append(reinterpret_cast<const char*>(layout), sizeof(layout));
        Append(record, params);
        const auto count = static_cast<unsigned>(draw.ranges.size());
        Append(record, count);
        for (const auto& range : draw.ranges)
        {
            Append(record, range);
        }
        record += SceneryDiagnostic(draw);
        Add("DRAW", record);
        if (originalVertices && originalIndices)
        {
            std::string comparison;
            const unsigned pair[]{vertexBuffer, indexBuffer, originalVertices, originalIndices};
            comparison.append(reinterpret_cast<const char*>(pair), sizeof(pair));
            Add("PAIR", comparison);
        }
    }

    // Record target dimensions and each pane's scissor before its geometry is submitted.
    void Window(unsigned window, unsigned width, unsigned height, D3D11_RECT scissor)
    {
        std::string record;
        Append(record, window);
        Append(record, width);
        Append(record, height);
        Append(record, scissor);
        Add("WIND", record);
    }

    // Transfer the completed byte stream to the asynchronous diagnostic writer.
    std::string Finish()
    {
        return std::move(bytes);
    }

  private:
    // Append a fixed-layout numeric value without serializing pointers or engine owners.
    template <class Value> static void Append(std::string& output, const Value& value)
    {
        static_assert(std::is_trivially_copyable_v<Value>);
        output.append(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    // Reject oversized records without emitting an incomplete archive entry.
    bool Add(std::string_view tag, const std::string& record)
    {
        if (tag.size() != 4 || bytes.size() + 8 + record.size() > maximumBytes)
        {
            return false;
        }
        bytes.append(tag);
        Append(bytes, static_cast<std::uint32_t>(record.size()));
        bytes += record;
        return true;
    }

    // Copy an input buffer without mapping or altering the engine's allocation.
    unsigned Buffer(RenderDevice& gpu, ID3D11Buffer* source)
    {
        if (!source)
        {
            return 0;
        }
        if (const auto found = buffers.find(source); found != buffers.end())
        {
            return found->second;
        }
        D3D11_BUFFER_DESC descriptor{};
        source->GetDesc(&descriptor);
        if (descriptor.ByteWidth > maximumBytes - std::min(maximumBytes, bytes.size()) ||
            descriptor.ByteWidth > 16u * 1024 * 1024)
        {
            return 0;
        }
        descriptor.Usage = D3D11_USAGE_STAGING;
        descriptor.BindFlags = descriptor.MiscFlags = descriptor.StructureByteStride = 0;
        descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        if (FAILED(gpu.device->CreateBuffer(&descriptor, nullptr, &staging)))
        {
            return 0;
        }
        gpu.immediate->CopyResource(staging.Get(), source);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(gpu.immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        {
            return 0;
        }
        const auto id = static_cast<unsigned>(buffers.size() + 1);
        std::string record;
        Append(record, id);
        record.append(static_cast<const char*>(mapped.pData), descriptor.ByteWidth);
        gpu.immediate->Unmap(staging.Get(), 0);
        if (!Add("BUFF", record))
        {
            return 0;
        }
        buffers.emplace(source, id);
        return id;
    }

    // Preserve all exposed 2D mip levels, including compressed block rows and padded GPU pitches.
    unsigned Texture(RenderDevice& gpu, ID3D11ShaderResourceView* source)
    {
        if (!source)
        {
            return 0;
        }
        if (const auto found = textures.find(source); found != textures.end())
        {
            return found->second;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        source->GetDesc(&view);
        ComPtr<ID3D11Resource> resource;
        source->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || FAILED(resource.As(&texture)))
        {
            return 0;
        }
        D3D11_TEXTURE2D_DESC descriptor{};
        texture->GetDesc(&descriptor);
        const auto firstMip = view.Texture2D.MostDetailedMip;
        if (descriptor.ArraySize != 1 || descriptor.SampleDesc.Count != 1 || firstMip >= descriptor.MipLevels)
        {
            return 0;
        }
        descriptor.Width = std::max(1u, descriptor.Width >> firstMip);
        descriptor.Height = std::max(1u, descriptor.Height >> firstMip);
        descriptor.MipLevels = std::min(view.Texture2D.MipLevels, descriptor.MipLevels - firstMip);
        // Bound readback memory before allocating a staging texture, including padded block rows.
        const std::uint64_t upperBound = std::uint64_t(descriptor.Width + 256) * (descriptor.Height + 4) * 16;
        if (upperBound > 320u * 1024 * 1024 || bytes.size() + upperBound / 8 > maximumBytes)
        {
            return 0;
        }
        descriptor.Usage = D3D11_USAGE_STAGING;
        descriptor.BindFlags = descriptor.MiscFlags = 0;
        descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        if (FAILED(gpu.device->CreateTexture2D(&descriptor, nullptr, &staging)))
        {
            return 0;
        }
        const bool compressed =
            (descriptor.Format >= DXGI_FORMAT_BC1_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC5_SNORM) ||
            (descriptor.Format >= DXGI_FORMAT_BC6H_TYPELESS &&
             descriptor.Format <= DXGI_FORMAT_BC7_UNORM_SRGB);
        const auto id = static_cast<unsigned>(textures.size() + 1);
        std::string record;
        Append(record, id);
        Append(record, descriptor);
        Append(record, view.Format);
        for (unsigned mip = 0; mip < descriptor.MipLevels; ++mip)
        {
            gpu.immediate->CopySubresourceRegion(staging.Get(), mip, 0, 0, 0, texture.Get(), firstMip + mip,
                                               nullptr);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(gpu.immediate->Map(staging.Get(), mip, D3D11_MAP_READ, 0, &mapped)))
            {
                return 0;
            }
            const auto height = std::max(1u, descriptor.Height >> mip);
            const auto rows = compressed ? (height + 3) / 4 : height;
            const auto size = std::uint64_t(mapped.RowPitch) * rows;
            if (bytes.size() + record.size() + size + 16 > maximumBytes)
            {
                gpu.immediate->Unmap(staging.Get(), mip);
                return 0;
            }
            Append(record, mapped.RowPitch);
            Append(record, rows);
            record.append(static_cast<const char*>(mapped.pData), static_cast<std::size_t>(size));
            gpu.immediate->Unmap(staging.Get(), mip);
        }
        if (!Add("TEX2", record))
        {
            return 0;
        }
        textures.emplace(source, id);
        return id;
    }

    std::size_t maximumBytes;
    std::string bytes;
    std::unordered_map<ID3D11Buffer*, unsigned> buffers;
    std::unordered_map<ID3D11ShaderResourceView*, unsigned> textures;
};
} // namespace ws
