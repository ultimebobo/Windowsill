// DDS decoding and automatic masks use the same D3D11 resources and shader as
// the plugin. WARP makes the editor independent of the game's GPU/session.
#include <DDSTextureLoader.h>
#include "windows/TextureAperture.h"
#include "config/Aperture.h"
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

using Microsoft::WRL::ComPtr;
namespace
{
void Check(HRESULT hr)
{
    if (FAILED(hr))
    {
        throw std::runtime_error("D3D/DDS operation failed: " + std::to_string(static_cast<unsigned>(hr)));
    }
}
void Write(const void* bytes, size_t count)
{
    if (std::fwrite(bytes, 1, count, stdout) != count)
    {
        throw std::runtime_error("Could not write texture output");
    }
}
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
int wmain(int argc, wchar_t** argv)
{
    try
    {
        const std::wstring_view mode = argc > 1 ? argv[1] : L"";
        if (argc < 3 || (mode != L"preview" && mode != L"auto" && mode != L"validate"))
        {
            throw std::runtime_error("Usage: WindowsillTextureTool preview|auto <diffuse.dds> [normal.dds], "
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
        Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION,
                                &device, nullptr, &context));
        auto load = [&](const wchar_t* file)
        {
            ComPtr<ID3D11ShaderResourceView> view;
            Check(DirectX::CreateDDSTextureFromFileEx(device.Get(), file, 0, D3D11_USAGE_DEFAULT,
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
        if (mode == L"auto")
        {
            ComPtr<ID3D11ShaderResourceView> normal;
            if (argc > 3)
            {
                normal = load(argv[3]);
            }
            ComPtr<ID3DBlob> code, errors;
            const auto compiled = ws::CompileTextureAperture(&code, &errors);
            if (FAILED(compiled) && errors)
            {
                std::cerr << static_cast<const char*>(errors->GetBufferPointer());
            }
            Check(compiled);
            ComPtr<ID3D11ComputeShader> shader;
            Check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                              &shader));
            ComPtr<ID3D11ShaderResourceView> mask;
            Check(ws::MakeTextureAperture(device.Get(), context.Get(), shader.Get(), diffuse.Get(),
                                          normal.Get(), false, &mask));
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
            constexpr const char* preview = R"(
Texture2D<float4> Source : register(t0);
RWTexture2D<float4> Target : register(u0);
[numthreads(8, 8, 1)]
void Main(uint3 p : SV_DispatchThreadID)
{
    uint width, height;
    Target.GetDimensions(width, height);
    if (p.x < width && p.y < height)
    {
        Target[p.xy] = float4(Source.Load(int3(p.xy, 0)).rgb, 1);
    }
})";
            ComPtr<ID3DBlob> code, errors;
            Check(D3DCompile(preview, std::strlen(preview), "DDS preview", nullptr, nullptr, "Main", "cs_5_0",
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
