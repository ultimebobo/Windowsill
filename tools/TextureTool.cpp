// DDS decoding and automatic masks use the same D3D11 resources and shader as
// the plugin. WARP makes the editor independent of the game's GPU/session.
#include <DDSTextureLoader.h>
#include "TexturePreviewSource.h"
#include "windows/TextureAperture.h"
#include "config/Aperture.h"
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string_view>

using Microsoft::WRL::ComPtr;
namespace
{
// Key bytecode by complete source, entry point, target, and flags, independently of texture data.
std::filesystem::path ShaderCacheFile(const std::filesystem::path& directory, const char* entry)
{
    std::uint64_t fingerprint = 14695981039346656037ull;
    for (const auto byte : ws::textureApertureSource)
    {
        fingerprint = (fingerprint ^ byte) * 1099511628211ull;
    }
    for (const auto byte : ws::textureApertureShaderTarget)
    {
        fingerprint = (fingerprint ^ static_cast<unsigned char>(byte)) * 1099511628211ull;
    }
    for (unsigned shift = 0; shift < 32; shift += 8)
    {
        fingerprint = (fingerprint ^ ((ws::textureApertureShaderFlags >> shift) & 255)) * 1099511628211ull;
    }
    std::ostringstream name;
    name << entry << '-' << std::hex << fingerprint << ".cso";
    return directory / name.str();
}

// Reuse offline shader compilation across validation cases and recover safely from invalid cached bytecode.
ComPtr<ID3D11ComputeShader> ApertureShader(ID3D11Device* device, const std::filesystem::path& directory,
                                           const char* entry)
{
    const auto cacheFile = ShaderCacheFile(directory, entry);
    ComPtr<ID3DBlob> code, errors;
    ComPtr<ID3D11ComputeShader> shader;
    if (SUCCEEDED(D3DReadFileToBlob(cacheFile.c_str(), &code)) &&
        SUCCEEDED(
            device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)))
    {
        return shader;
    }
    code.Reset();
    const auto compiled = ws::CompileTextureAperture(&code, &errors, entry);
    if (FAILED(compiled) && errors)
    {
        std::cerr << static_cast<const char*>(errors->GetBufferPointer());
    }
    if (FAILED(compiled))
    {
        throw std::runtime_error("Aperture shader compilation failed");
    }
    const auto created = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                     shader.ReleaseAndGetAddressOf());
    if (FAILED(created))
    {
        throw std::runtime_error("Aperture shader creation failed");
    }
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (!error)
    {
        // This cache is optional. Read-only installations still generate identical masks.
        D3DWriteBlobToFile(code.Get(), cacheFile.c_str(), TRUE);
    }
    return shader;
}

// Throw when a Direct3D or DDS operation fails.
void Check(HRESULT hr)
{
    if (FAILED(hr))
    {
        throw std::runtime_error("D3D/DDS operation failed: " + std::to_string(static_cast<unsigned>(hr)));
    }
}
// Write binary preview data to standard output.
void Write(const void* bytes, size_t count)
{
    if (std::fwrite(bytes, 1, count, stdout) != count)
    {
        throw std::runtime_error("Could not write texture output");
    }
}
// Copy a GPU texture to CPU memory and write its dimensions and pixel rows.
void Readback(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture, unsigned channels)
{
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    const unsigned dimensions[]{desc.Width, desc.Height};
    Write(dimensions, sizeof(dimensions));
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    Check(device->CreateTexture2D(&desc, nullptr, &staging));
    context->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (unsigned y = 0; y < desc.Height; ++y)
    {
        Write(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch, desc.Width * channels);
    }
    context->Unmap(staging.Get(), 0);
}
} // namespace
// Decode a DDS preview, classify glass, generate an aperture mask, or validate a profile.
int wmain(int argc, wchar_t** argv)
{
    try
    {
        const std::wstring_view mode = argc > 1 ? argv[1] : L"";
        if (argc < 3 || (mode != L"channels" && mode != L"preview" && mode != L"auto" && mode != L"classify" && mode != L"validate" && mode != L"analyze"))
        {
            throw std::runtime_error(
                "Usage: WindowsillTextureTool preview|auto|classify <diffuse.dds> [normal.dds|-] "
                "[environment-mask.dds|-] [glow.dds|-] [material-mask.dds|-], "
                "or validate <file.apertures>");
        }
        if (mode == L"validate")
        {
            std::ifstream input{std::filesystem::path(argv[2])};
            if (!input)
            {
                throw std::runtime_error("Cannot open aperture file");
            }
            const auto profiles = ws::ReadApertures(input);
            std::cout << profiles.size() << " valid profiles\n";
            return 0;
        }
        _setmode(_fileno(stdout), _O_BINARY);
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0};
        auto creation = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1,
                                          D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(creation))
        {
            creation = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1,
                                          D3D11_SDK_VERSION, &device, nullptr, &context);
        }
        Check(creation);
        // Load data channels in authored color space, optionally skipping oversized mips.
        auto load = [&](const wchar_t* file, size_t maxSize = 0)
        {
            ComPtr<ID3D11ShaderResourceView> view;
            Check(DirectX::CreateDDSTextureFromFileEx(device.Get(), file, maxSize, D3D11_USAGE_DEFAULT,
                                                      D3D11_BIND_SHADER_RESOURCE, 0, 0,
                                                      DirectX::DDS_LOADER_IGNORE_SRGB, nullptr, &view));
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            view->GetDesc(&desc);
            if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
            {
                throw std::runtime_error("Only 2D DDS textures are supported");
            }
            return view;
        };
        auto diffuse = load(argv[2]);
        if (mode == L"auto" || mode == L"classify" || mode == L"analyze")
        {
            ComPtr<ID3D11ShaderResourceView> normal;
            if (argc > 3 && std::wstring_view(argv[3]) != L"-")
            {
                normal = load(argv[3]);
            }
            // Treat an unreadable optional map as absent, as the renderer does.
            const auto optionalMap = [&](int index) -> ComPtr<ID3D11ShaderResourceView>
            {
                if (argc <= index || std::wstring_view(argv[index]) == L"-")
                {
                    return {};
                }
                try
                {
                    return load(argv[index], 2048);
                }
                catch (const std::runtime_error&)
                {
                    return {};
                }
            };
            const auto environmentMask = optionalMap(4);
            const auto glow = optionalMap(5);
            const auto materialMask = optionalMap(6);
            // Compile the same aperture pass used by the renderer.
            const auto compile = [&](const char* entry)
            {
                return ApertureShader(device.Get(),
                                      std::filesystem::path(argv[0]).parent_path() / L"shader-cache", entry);
            };
            const auto shader = compile("MakeMask");
            const auto atlasClassifier = compile("ClassifyAtlas");
            const auto captureShader = compile("CaptureApertureFeatures");
            ComPtr<ID3D11ShaderResourceView> mask;
            ws::ApertureAnalysis analysis;
            Check(ws::MakeTextureAperture(device.Get(), context.Get(), shader.Get(), diffuse.Get(),
                                          normal.Get(), false, &mask, atlasClassifier.Get(),
                                          environmentMask.Get(), glow.Get(), materialMask.Get(),
                                          mode == L"analyze" ? &analysis : nullptr, captureShader.Get()));
            if (mode == L"analyze")
            {
                const unsigned header[]{analysis.width, analysis.height, analysis.sourceFlags, sizeof(ws::ApertureFeature)};
                Write(header, sizeof(header));
                Write(analysis.features.data(), analysis.features.size() * sizeof(ws::ApertureFeature));
            }
            if (mode == L"classify")
            {
                const auto classifier = compile("ClassifyStainedGlass");
                ComPtr<ID3D11ShaderResourceView> material;
                Check(ws::MakeStainedGlassMaterial(device.Get(), context.Get(), classifier.Get(),
                                                   diffuse.Get(), false, mask.Get(), &material));
                ComPtr<ID3D11Resource> resource;
                material->GetResource(&resource);
                ComPtr<ID3D11Texture2D> texture;
                Check(resource.As(&texture));
                Readback(device.Get(), context.Get(), texture.Get(), 4);
                return 0;
            }
            ComPtr<ID3D11Resource> resource;
            mask->GetResource(&resource);
            ComPtr<ID3D11Texture2D> texture;
            Check(resource.As(&texture));
            Readback(device.Get(), context.Get(), texture.Get(), 1);
        }
        else
        {
            ComPtr<ID3D11Resource> resource;
            diffuse->GetResource(&resource);
            ComPtr<ID3D11Texture2D> source;
            Check(resource.As(&source));
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            if (desc.Width > 8192 || desc.Height > 8192)
            {
                throw std::runtime_error("Editor supports textures up to 8192 pixels per edge");
            }
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            desc.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> output;
            Check(device->CreateTexture2D(&desc, nullptr, &output));
            ComPtr<ID3D11UnorderedAccessView> target;
            Check(device->CreateUnorderedAccessView(output.Get(), nullptr, &target));
            ComPtr<ID3DBlob> code, errors;
            Check(D3DCompile(ws::texturePreviewSource, sizeof(ws::texturePreviewSource),
                             "TexturePreview.hlsl", nullptr, nullptr, mode == L"channels" ? "Channels" : "Main", "cs_5_0",
                             D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors));
            ComPtr<ID3D11ComputeShader> shader;
            Check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                              &shader));
            context->CSSetShader(shader.Get(), nullptr, 0);
            auto* input = diffuse.Get();
            auto* uav = target.Get();
            context->CSSetShaderResources(0, 1, &input);
            context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
            context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
            uav = nullptr;
            context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
            Readback(device.Get(), context.Get(), output.Get(), 4);
        }
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
