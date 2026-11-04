#include "TestSupport.h"
#include "rendering/RetainedTexture.h"
#include <array>
#include <vector>

namespace
{
using Microsoft::WRL::ComPtr;
using test::Require;

void RequireD3D(HRESULT result)
{
    Require(SUCCEEDED(result), "texture lifetime fixture D3D call failed");
}

// Model a host-managed view whose lifetime ends on cell unload independently
// of outside COM references. Count late calls instead of dereferencing freed memory.
class HostView final : public ID3D11ShaderResourceView
{
  public:
    explicit HostView(ID3D11ShaderResourceView* view) : view(view) {}
    void Retire()
    {
        retired = true;
        view.Reset();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** output) override
    {
        *output = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        ++retainedCalls;
        lateCalls += retired;
        return ++references;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        lateCalls += retired;
        return --references;
    }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** output) override
    {
        view->GetDevice(output);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override
    {
        return E_NOTIMPL;
    }
    void STDMETHODCALLTYPE GetResource(ID3D11Resource** output) override
    {
        view->GetResource(output);
    }
    void STDMETHODCALLTYPE GetDesc(D3D11_SHADER_RESOURCE_VIEW_DESC* output) override
    {
        view->GetDesc(output);
    }

    unsigned retainedCalls{}, lateCalls{};

  private:
    ComPtr<ID3D11ShaderResourceView> view;
    ULONG references{1};
    bool retired{};
};

ComPtr<ID3D11ShaderResourceView> MakeView(ID3D11Device& device, bool cube)
{
    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = texture.Height = 8;
    texture.MipLevels = 4;
    texture.ArraySize = cube ? 6 : 1;
    texture.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    texture.SampleDesc.Count = 1;
    texture.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    texture.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
    std::array<unsigned, 64> pixels;
    pixels.fill(0xff493827);
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    for (unsigned face = 0; face < texture.ArraySize; ++face)
    {
        for (unsigned mip = 0; mip < texture.MipLevels; ++mip)
        {
            data.push_back({pixels.data(), (8u >> mip) * 4, 0});
        }
    }
    ComPtr<ID3D11Texture2D> resource;
    RequireD3D(device.CreateTexture2D(&texture, data.data(), &resource));
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    descriptor.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    descriptor.ViewDimension = cube ? D3D11_SRV_DIMENSION_TEXTURECUBE : D3D11_SRV_DIMENSION_TEXTURE2D;
    // The 2D and cube descriptor members have identical mip fields.
    descriptor.Texture2D.MostDetailedMip = 1;
    descriptor.Texture2D.MipLevels = 2;
    ComPtr<ID3D11ShaderResourceView> view;
    RequireD3D(device.CreateShaderResourceView(resource.Get(), &descriptor, &view));
    return view;
}

void CheckRetirementFailure(ID3D11Device& device)
{
    auto view = MakeView(device, true);
    HostView host(view.Get());
    // Reproduce the old ownership path: AddRef alone keeps a host view in Draw.
    ComPtr<ID3D11ShaderResourceView> retained = &host;
    host.Retire();
    retained.Reset();
    Require(host.lateCalls == 1, "old view retention did not reproduce a call after host retirement");
}

void CheckRetainedView(ID3D11Device& device, bool cube)
{
    auto original = MakeView(device, cube);
    HostView host(original.Get());
    const auto dimension = cube ? D3D11_SRV_DIMENSION_TEXTURECUBE : D3D11_SRV_DIMENSION_TEXTURE2D;
    auto retained = ws::RetainTextureView(&host, dimension);
    Require(retained && retained.Get() != original.Get() && retained.Get() != &host,
            "capture retained the host view instead of an independent view");
    Require(host.retainedCalls == 0, "capture acquired an outside reference to the host view");
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    retained->GetDesc(&descriptor);
    Require(descriptor.ViewDimension == dimension && descriptor.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
                descriptor.Texture2D.MostDetailedMip == 1 && descriptor.Texture2D.MipLevels == 2,
            "retention changed the source format, dimensions or exposed mips");
    {
        ComPtr<ID3D11Resource> before, after;
        original->GetResource(&before);
        retained->GetResource(&after);
        Require(before.Get() == after.Get(), "retention copied texture storage instead of sharing it");
    }
    original.Reset();
    host.Retire();

    // Exercise snapshot copies, moves and replacement after all host ownership ends.
    std::vector<ComPtr<ID3D11ShaderResourceView>> snapshot{retained, retained};
    auto frame = snapshot;
    snapshot.clear();
    retained.Reset();
    snapshot = std::move(frame);
    ComPtr<ID3D11Resource> resource;
    snapshot.front()->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    RequireD3D(resource.As(&texture));
    D3D11_TEXTURE2D_DESC textureDesc{};
    texture->GetDesc(&textureDesc);
    textureDesc.Usage = D3D11_USAGE_STAGING;
    textureDesc.BindFlags = textureDesc.MiscFlags = 0;
    textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    RequireD3D(device.CreateTexture2D(&textureDesc, nullptr, &staging));
    ComPtr<ID3D11DeviceContext> context;
    device.GetImmediateContext(&context);
    context->CopyResource(staging.Get(), texture.Get());
    const auto subresource = D3D11CalcSubresource(1, cube ? 5 : 0, textureDesc.MipLevels);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    RequireD3D(context->Map(staging.Get(), subresource, D3D11_MAP_READ, 0, &mapped));
    const auto pixel = *static_cast<const unsigned*>(mapped.pData);
    context->Unmap(staging.Get(), subresource);
    Require(pixel == 0xff493827, "retained texture data did not survive host unload");
    snapshot.clear();
    Require(host.lateCalls == 0, "snapshot cleanup called a retired host view");
}

void CheckInvalidInputs(ID3D11Device& device)
{
    Require(!ws::RetainTextureView(nullptr), "null source was retained");
    auto cube = MakeView(device, true);
    auto flat = MakeView(device, false);
    Require(!ws::RetainTextureView(cube.Get()), "cube accepted as a 2D surface");
    Require(!ws::RetainTextureView(flat.Get(), D3D11_SRV_DIMENSION_TEXTURECUBE),
            "2D surface accepted as an environment map");
}
void CheckTextureIdentity(ID3D11Device& device)
{
    auto original = MakeView(device, false);
    auto retained = ws::RetainTextureView(original.Get());
    Require(ws::SameTexture2DView(original.Get(), retained.Get()),
            "independent views of identical pixels did not share their cache identity");
    Require(ws::SameTexture2DView(nullptr, nullptr) && !ws::SameTexture2DView(original.Get(), nullptr),
            "absent optional normal map identity is incorrect");
    auto other = MakeView(device, false);
    Require(!ws::SameTexture2DView(original.Get(), other.Get()),
            "distinct texture resources shared a cache identity");
    ComPtr<ID3D11Resource> resource;
    original->GetResource(&resource);
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    original->GetDesc(&descriptor);
    const auto checkChangedView = [&](const D3D11_SHADER_RESOURCE_VIEW_DESC& changed)
    {
        ComPtr<ID3D11ShaderResourceView> view;
        RequireD3D(device.CreateShaderResourceView(resource.Get(), &changed, &view));
        Require(!ws::SameTexture2DView(original.Get(), view.Get()),
                "changed format or exposed streaming mips reused a stale aperture identity");
    };
    auto changed = descriptor;
    changed.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    checkChangedView(changed);
    changed = descriptor;
    changed.Texture2D.MostDetailedMip = 2;
    checkChangedView(changed);
    changed = descriptor;
    changed.Texture2D.MipLevels = 1;
    checkChangedView(changed);
}
} // namespace

int main()
{
    ComPtr<ID3D11Device> device;
    RequireD3D(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, nullptr));
    return test::Run({
        {"old host-view retirement failure", [&] { CheckRetirementFailure(*device.Get()); }},
        {"retained environment map", [&] { CheckRetainedView(*device.Get(), true); }},
        {"retained surface texture", [&] { CheckRetainedView(*device.Get(), false); }},
        {"unsupported texture views", [&] { CheckInvalidInputs(*device.Get()); }},
        {"texture resource and exposed-view identity", [&] { CheckTextureIdentity(*device.Get()); }},
    });
}
