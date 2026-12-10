// Replay archived scenery through the production D3D bindings on a software device and save a BMP.
#pragma once
#include "rendering/DrawBindings.h"
#include <DirectXPackedVector.h>
#include <iostream>
#include <span>
#include <sstream>

namespace ws::replay
{
// Read fixed-layout fields with a bounds check before touching diagnostic file bytes.
class Reader
{
  public:
    std::span<const char> bytes;
    // Copy an aligned numeric field from potentially unaligned archive bytes.
    template <class Value> Value Read()
    {
        Value value{};
        const auto data = Take(sizeof(value));
        std::memcpy(&value, data.data(), sizeof(value));
        return value;
    }
    // Advance to the next payload while rejecting incomplete records.
    std::span<const char> Take(std::size_t count)
    {
        if (count > bytes.size())
        {
            throw std::runtime_error("Incomplete scenery replay record");
        }
        const auto result = bytes.first(count);
        bytes = bytes.subspan(count);
        return result;
    }
};

// Require successful offline resource reconstruction.
inline void Check(HRESULT result)
{
    if (FAILED(result))
    {
        throw std::runtime_error(fmt::format("Replay D3D error {:08X}", static_cast<unsigned>(result)));
    }
}

// Save the linear floating-point scenery target as an ordinary sRGB bitmap.
inline void Save(RenderDevice& gpu, const char* path)
{
    D3D11_TEXTURE2D_DESC descriptor{};
    gpu.sceneTexture->GetDesc(&descriptor);
    descriptor.Usage = D3D11_USAGE_STAGING;
    descriptor.BindFlags = descriptor.MiscFlags = 0;
    descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    Check(gpu.device->CreateTexture2D(&descriptor, nullptr, &staging));
    gpu.context->CopyResource(staging.Get(), gpu.sceneTexture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::vector<std::uint8_t> pixels(std::size_t(descriptor.Width) * descriptor.Height * 4);
    for (unsigned y = 0; y < descriptor.Height; ++y)
    {
        const auto* row = reinterpret_cast<const std::uint16_t*>(static_cast<const char*>(mapped.pData) +
                                                                 y * mapped.RowPitch);
        for (unsigned x = 0; x < descriptor.Width; ++x)
        {
            for (unsigned channel = 0; channel < 3; ++channel)
            {
                const float linear = DirectX::PackedVector::XMConvertHalfToFloat(row[x * 4 + channel]);
                const float encoded = linear <= .0031308f
                                          ? linear * 12.92f
                                          : 1.055f * std::pow(std::max(0.f, linear), 1 / 2.4f) - .055f;
                pixels[(std::size_t(y) * descriptor.Width + x) * 4 + 2 - channel] =
                    static_cast<std::uint8_t>(std::clamp(encoded, 0.f, 1.f) * 255);
            }
        }
    }
    gpu.context->Unmap(staging.Get(), 0);
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
    file.bfSize = file.bfOffBits + static_cast<unsigned>(pixels.size());
    BITMAPINFOHEADER image{};
    image.biSize = sizeof(image);
    image.biWidth = descriptor.Width;
    image.biHeight = -static_cast<LONG>(descriptor.Height);
    image.biPlanes = 1;
    image.biBitCount = 32;
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file), sizeof(file));
    output.write(reinterpret_cast<const char*>(&image), sizeof(image));
    output.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
    if (!output)
    {
        throw std::runtime_error("Cannot write replay bitmap");
    }
    gpu.depthTexture->GetDesc(&descriptor);
    descriptor.Usage = D3D11_USAGE_STAGING;
    descriptor.BindFlags = descriptor.MiscFlags = 0;
    descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.Reset();
    Check(gpu.device->CreateTexture2D(&descriptor, nullptr, &staging));
    gpu.context->CopyResource(staging.Get(), gpu.depthTexture.Get());
    Check(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::ofstream depth(std::string(path) + ".depth", std::ios::binary);
    for (unsigned y = 0; y < descriptor.Height; ++y)
    {
        depth.write(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch, descriptor.Width * 4);
    }
    gpu.context->Unmap(staging.Get(), 0);
}

// Select an archived pane and optionally isolate terrain, object LOD, or detailed geometry.
inline int Render(RenderDevice& gpu, int argc, char** argv)
{
    if (argc < 4)
    {
        throw std::runtime_error(
            "Usage: WindowsillComponentTests archive.scenery window output.bmp [all|terrain|lod|detail]");
    }
    std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size < 12 || size > 256u * 1024 * 1024)
    {
        throw std::runtime_error("Invalid scenery replay size");
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    input.read(bytes.data(), bytes.size());
    Reader archive{{bytes.data(), bytes.size()}};
    const auto signature = archive.Take(8);
    if (std::string_view(signature.data(), signature.size()) != "WSREPLAY" || archive.Read<unsigned>() != 1)
    {
        throw std::runtime_error("Unsupported scenery replay");
    }
    const unsigned selected = std::stoul(argv[2]);
    const std::string mode = argc > 4 ? argv[4] : "all";
    std::unordered_map<unsigned, ComPtr<ID3D11Buffer>> buffers;
    std::unordered_map<unsigned, std::span<const char>> bufferBytes;
    std::unordered_map<unsigned, ComPtr<ID3D11ShaderResourceView>> textures;
    std::unordered_map<unsigned, std::shared_ptr<LandscapeSurface>> landscapes;
    std::unordered_map<unsigned, std::array<ComPtr<ID3D11ShaderResourceView>, 4>> coatings;
    Config settings;
    DrawBindings bindings(gpu, settings);
    bool ready = false;
    unsigned paramsBytes = sizeof(RenderParams);
    unsigned draws = 0;
    std::unordered_set<unsigned> submitted;
    while (!archive.bytes.empty())
    {
        const auto name = archive.Take(4);
        const std::string_view tag(name.data(), name.size());
        Reader record{archive.Take(archive.Read<unsigned>())};
        if (tag == "SCHM")
        {
            std::istringstream schema(std::string(record.bytes.data(), record.bytes.size()));
            std::string name;
            unsigned offset;
            while (schema >> name >> offset)
            {
                if (name == "paramsBytes")
                {
                    paramsBytes = offset;
                }
            }
        }
        else if (tag == "BUFF")
        {
            const auto id = record.Read<unsigned>();
            bufferBytes[id] = record.bytes;
            D3D11_BUFFER_DESC descriptor{};
            descriptor.ByteWidth = static_cast<unsigned>(record.bytes.size());
            descriptor.Usage = D3D11_USAGE_IMMUTABLE;
            descriptor.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER;
            const D3D11_SUBRESOURCE_DATA data{record.bytes.data(), 0, 0};
            Check(gpu.device->CreateBuffer(&descriptor, &data, &buffers[id]));
        }
        else if (tag == "TEX2")
        {
            const auto id = record.Read<unsigned>();
            auto descriptor = record.Read<D3D11_TEXTURE2D_DESC>();
            const auto format = record.Read<DXGI_FORMAT>();
            std::vector<D3D11_SUBRESOURCE_DATA> levels;
            for (unsigned mip = 0; mip < descriptor.MipLevels; ++mip)
            {
                const auto pitch = record.Read<unsigned>(), rows = record.Read<unsigned>();
                const auto pixels = record.Take(std::size_t(pitch) * rows);
                levels.push_back({pixels.data(), pitch, pitch * rows});
            }
            descriptor.Usage = D3D11_USAGE_IMMUTABLE;
            descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            descriptor.CPUAccessFlags = 0;
            ComPtr<ID3D11Texture2D> texture;
            Check(gpu.device->CreateTexture2D(&descriptor, levels.data(), &texture));
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = format;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = descriptor.MipLevels;
            Check(gpu.device->CreateShaderResourceView(texture.Get(), &view, &textures[id]));
        }
        else if (tag == "LAND")
        {
            const auto vertices = record.Read<unsigned>();
            auto material = std::make_shared<LandscapeSurface>();
            for (auto& layer : material->diffuse)
            {
                const auto texture = record.Read<unsigned>();
                layer = texture ? textures.at(texture) : nullptr;
            }
            for (auto& layer : material->normal)
            {
                const auto texture = record.Read<unsigned>();
                layer = texture ? textures.at(texture) : nullptr;
            }
            material->flags = record.Read<Float4>();
            landscapes[vertices] = std::move(material);
        }
        else if (tag == "PROJ")
        {
            const auto vertices = record.Read<unsigned>();
            auto& coating = coatings[vertices];
            for (auto& texture : coating)
            {
                const auto id = record.Read<unsigned>();
                texture = id ? textures.at(id) : nullptr;
            }
        }
        else if (tag == "WIND")
        {
            const auto window = record.Read<unsigned>();
            const auto width = record.Read<unsigned>(), height = record.Read<unsigned>();
            if ((selected && window != selected) || ready)
            {
                continue;
            }
            const unsigned outputWidth = std::min(1720u, width);
            const unsigned outputHeight = std::max(1u, outputWidth * height / width);
            if (!gpu.Resize(outputWidth, outputHeight, 1))
            {
                throw std::runtime_error("Replay target allocation failed");
            }
            gpu.context->ClearState();
            auto* target = gpu.sceneRTV.Get();
            const float clear[]{.025f, .05f, .09f, 1};
            gpu.context->ClearRenderTargetView(target, clear);
            gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
            gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
            const D3D11_VIEWPORT viewport{0, 0, float(outputWidth), float(outputHeight), 0, 1};
            const D3D11_RECT scissor{0, 0, LONG(outputWidth), LONG(outputHeight)};
            gpu.context->RSSetViewports(1, &viewport);
            gpu.context->RSSetScissorRects(1, &scissor);
            gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            auto* constants = gpu.constants.Get();
            gpu.context->VSSetConstantBuffers(0, 1, &constants);
            gpu.context->PSSetConstantBuffers(0, 1, &constants);
            gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
            gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
            gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
            ready = true;
        }
        else if (tag == "DRAW")
        {
            const auto window = record.Read<unsigned>();
            const auto vertices = record.Read<unsigned>(), indices = record.Read<unsigned>();
            const auto diffuse = record.Read<unsigned>(), normal = record.Read<unsigned>(),
                       noise = record.Read<unsigned>();
            Draw draw;
            draw.descriptor = record.Read<std::uint64_t>();
            const auto layout = record.Read<std::array<unsigned, 15>>();
            RenderParams params{};
            const auto savedParams = record.Take(paramsBytes);
            std::memcpy(&params, savedParams.data(), std::min<std::size_t>(paramsBytes, sizeof(params)));
            const auto rangeCount = record.Read<unsigned>();
            for (unsigned range = 0; range < rangeCount; ++range)
            {
                draw.ranges.push_back(record.Read<IndexRange>());
            }
            if (!ready || (selected && window != selected) ||
                (!selected && !submitted.insert(vertices).second) || (mode == "terrain" && !layout[13]) ||
                (mode == "lod" && (!layout[12] || layout[13])) || (mode == "detail" && layout[12]))
            {
                continue;
            }
            draw.stride = layout[0];
            draw.uvOffset = layout[1];
            draw.colorOffset = layout[2];
            draw.normalOffset = layout[3];
            draw.landOffset = layout[4];
            draw.vertexCount = layout[5];
            draw.count = layout[6];
            draw.clampMode = layout[7];
            draw.hasUV = layout[8];
            draw.hasColor = layout[9];
            draw.hasVertexNormal = layout[10];
            draw.fullPrecision = layout[11];
            draw.distant = layout[12];
            draw.landscape = layout[13];
            draw.cullExteriorBackFaces = layout[14];
            draw.vertices = buffers.at(vertices);
            draw.indices = buffers.at(indices);
            draw.diffuse = textures.at(diffuse);
            draw.normal = normal ? textures.at(normal) : nullptr;
            draw.terrainNoise = noise ? textures.at(noise) : nullptr;
            draw.uvTransform = params.uvTransform;
            draw.surface = params.surface;
            draw.effect = params.effect;
            draw.tint = params.tint;
            draw.detail = params.detail;
            draw.diffuseSRGB = params.material.w > 0;
            draw.world = params.terrainLODWorld;
            draw.terrainLODRange = params.terrainLODRange;
            if (params.projectedParameters.y > 0)
            {
                auto coating = std::make_shared<ProjectedSurface>();
                coating->textures = coatings.at(vertices);
                coating->parameters = params.projectedParameters;
                coating->color = params.projectedColor;
                coating->tiling = params.projectedTiling;
                coating->flags = params.projectedFlags;
                draw.projectedSurface = std::move(coating);
            }
            if (const auto layers = landscapes.find(vertices); layers != landscapes.end())
            {
                draw.landscapeLayers = layers->second;
            }
            params.viewport.x = 1.f / gpu.sceneWidth;
            params.viewport.y = 1.f / gpu.sceneHeight;
            // The archive preserves material and geometry inputs; offline lighting excludes live shadow maps.
            params.shadow.x = 0;
            if (argc >= 11)
            {
                const Vec3 eye{std::stof(argv[5]), std::stof(argv[6]), std::stof(argv[7])};
                const Vec3 target{std::stof(argv[8]), std::stof(argv[9]), std::stof(argv[10])};
                const auto forward = target - eye;
                const float length = std::sqrt(Distance2(forward, {}));
                const float horizontal = std::hypot(forward.x, forward.y);
                const Vec3 f{forward.x / length, forward.y / length, forward.z / length};
                const Vec3 r{f.y / (horizontal / length), -f.x / (horizontal / length), 0};
                const Vec3 up{-f.z * r.y, f.z * r.x, f.x * r.y - f.y * r.x};
                Mat4 view{};
                const float aspect = float(gpu.sceneWidth) / gpu.sceneHeight;
                const Vec3 axes[]{r, {-up.x, -up.y, -up.z}, f};
                const float scales[]{1.2f, 1.2f * aspect, 1};
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    const unsigned row = axis == 2 ? 3 : axis;
                    view.m[row][0] = axes[axis].x * scales[axis];
                    view.m[row][1] = axes[axis].y * scales[axis];
                    view.m[row][2] = axes[axis].z * scales[axis];
                    view.m[row][3] =
                        -(axes[axis].x * eye.x + axes[axis].y * eye.y + axes[axis].z * eye.z) * scales[axis];
                }
                view.m[2][3] = params.exteriorDepth.x;
                params.view = view * params.skyBasis;
                Inverse(params.view, params.inverseView);
                Mat4 portal;
                Inverse(params.skyBasis, portal);
                const auto camera = Transform(portal, eye);
                params.camera.x = camera.x;
                params.camera.y = camera.y;
                params.camera.z = camera.z;
                params.exteriorClipPlane = {0, 0, 0, 1};
            }
            gpu.context->RSSetState(gpu.SceneryRasterizer(draw));
            if (bindings.PrepareDraw(draw, params.model, params, 0))
            {
                bindings.DrawRanges(draw);
                ++draws;
            }
        }
    }
    if (!ready || !draws)
    {
        throw std::runtime_error("No recorded draws for this replay window");
    }
    gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    Save(gpu, argv[3]);
    std::cout << "Replayed " << draws << " draws from window " << selected << '\n';
    return 0;
}
} // namespace ws::replay
