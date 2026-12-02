// Verify independent texture-view reuse, descriptor invalidation, and resource retirement.
#include "TestSupport.h"
#include "rendering/RetainedTextureCache.h"
#include <array>
#include <vector>

namespace
{
using Microsoft::WRL::ComPtr;
using test::Require;

// Require successful setup of the software-device fixture.
void RequireD3D(HRESULT result)
{
    Require(SUCCEEDED(result), "texture lifetime fixture D3D call failed");
}

// Model a host-managed view whose lifetime ends on cell unload independently
// of outside COM references. Count late calls instead of dereferencing freed memory.
class HostView final : public ID3D11ShaderResourceView
{
  public:
    // Wrap the borrowed host interface without extending its simulated lifetime.
    explicit HostView(ID3D11ShaderResourceView* view) : view(view) {}
    // Simulate host retirement independently of outside COM reference counts.
    void Retire()
    {
        retired = true;
        view.Reset();
    }
    // Reject unsupported host queries in the lifetime fixture.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** output) override
    {
        *output = nullptr;
        return E_NOINTERFACE;
    }
    // Record attempts to retain a host-managed view.
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        ++retainedCalls;
        lateCalls += retired;
        return ++references;
    }
    // Record releases that incorrectly occur after host retirement.
    ULONG STDMETHODCALLTYPE Release() override
    {
        lateCalls += retired;
        return --references;
    }
    // Forward a borrowed device query while the host is live.
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** output) override
    {
        view->GetDevice(output);
    }
    // Keep host-private data outside this interface-lifetime fixture.
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override
    {
        return E_NOTIMPL;
    }
    // Reject private-data writes on the simulated host view.
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override
    {
        return E_NOTIMPL;
    }
    // Reject retained private interfaces on the simulated host view.
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override
    {
        return E_NOTIMPL;
    }
    // Expose the resource while the live host owns its view.
    void STDMETHODCALLTYPE GetResource(ID3D11Resource** output) override
    {
        view->GetResource(output);
    }
    // Preserve the host descriptor for independent view creation.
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

// Create a texture fixture with a restricted exposed mip range.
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

// Reproduce the unsafe host-reference retention that independent views prevent.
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

// Verify retained views and copied snapshots survive host unload with the same pixels.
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

// Reject absent sources and mismatched texture dimensions.
void CheckInvalidInputs(ID3D11Device& device)
{
    Require(!ws::RetainTextureView(nullptr), "null source was retained");
    auto cube = MakeView(device, true);
    auto flat = MakeView(device, false);
    Require(!ws::RetainTextureView(cube.Get()), "cube accepted as a 2D surface");
    Require(!ws::RetainTextureView(flat.Get(), D3D11_SRV_DIMENSION_TEXTURECUBE),
            "2D surface accepted as an environment map");
}
// Compare independent views by their underlying resource and exposed pixels.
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
// Repeated captures and changing visible draws must reuse existing resources without pinning the cache.
void CheckCanonicalViewReuse(ID3D11Device& device)
{
    ws::RetainedTextureCache cache;
    auto original = MakeView(device, false);
    HostView host(original.Get());
    auto first = cache.Acquire(&host);
    auto alias = ws::RetainTextureView(original.Get());
    Require(first && first->view.Get() != original.Get() && cache.Acquire(alias.Get()) == first,
            "equivalent source views did not reuse one independent retained view");
    for (unsigned refresh = 0; refresh < 128; ++refresh)
    {
        std::vector<ws::TextureLease> visible(128);
        for (auto& draw : visible)
        {
            draw = cache.Acquire(&host);
            Require(draw == first, "head-turn visibility changes recreated an unchanged texture view");
        }
        cache.PruneExpired();
    }
    Require(cache.Size() == 1 && host.retainedCalls == 0,
            "view reuse retained a host-managed view or multiplied cache entries");
    std::weak_ptr<const ws::RetainedTexture> weak = first;
    original.Reset();
    alias.Reset();
    host.Retire();
    Require(first->view && !weak.expired(), "host unload invalidated a retained draw's view");
    first.reset();
    Require(weak.expired(), "the cache kept an unused retained view alive");
    cache.PruneExpired();
    Require(cache.Size() == 0 && host.lateCalls == 0,
            "retirement kept stale metadata or called the retired host view");
}
// Streaming changes and descriptor changes must not reuse views of different pixels.
void CheckCanonicalViewInvalidation(ID3D11Device& device)
{
    ws::RetainedTextureCache cache;
    Require(!cache.Acquire(nullptr), "null source entered the view cache");
    for (bool cube : {false, true})
    {
        const auto dimension = cube ? D3D11_SRV_DIMENSION_TEXTURECUBE : D3D11_SRV_DIMENSION_TEXTURE2D;
        auto source = MakeView(device, cube);
        auto first = cache.Acquire(source.Get(), dimension);
        Require(first && cache.Acquire(source.Get(), dimension) == first, "cube or 2D view was not reused");
        Require(!cache.Acquire(source.Get(),
                               cube ? D3D11_SRV_DIMENSION_TEXTURE2D : D3D11_SRV_DIMENSION_TEXTURECUBE),
                "a view was retained with the wrong dimension");
        ComPtr<ID3D11Resource> resource;
        source->GetResource(&resource);
        D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
        source->GetDesc(&descriptor);
        for (unsigned change = 0; change < 3; ++change)
        {
            auto changed = descriptor;
            if (change == 0)
            {
                changed.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            }
            if (change == 1)
            {
                changed.Texture2D.MostDetailedMip = 2;
            }
            if (change == 2)
            {
                changed.Texture2D.MipLevels = 1;
            }
            ComPtr<ID3D11ShaderResourceView> replacement;
            RequireD3D(device.CreateShaderResourceView(resource.Get(), &changed, &replacement));
            auto retained = cache.Acquire(replacement.Get(), dimension);
            Require(retained && retained != first && cache.Acquire(replacement.Get(), dimension) == retained,
                    "changed texture format or streaming mip range reused a stale retained view");
        }
        auto streamed = MakeView(device, cube);
        Require(cache.Acquire(streamed.Get(), dimension) != first,
                "a replacement GPU resource reused its predecessor's retained view");
    }
    // Metadata cleanup must be bounded and must leave live draw leases usable.
    std::vector<ws::TextureLease> leases;
    for (unsigned index = 0; index < 96; ++index)
    {
        auto source = MakeView(device, false);
        leases.push_back(cache.Acquire(source.Get()));
    }
    auto live = leases.front();
    leases.clear();
    const auto before = cache.Size();
    cache.PruneExpired(3);
    Require(cache.Size() >= before - 3, "one cleanup step swept the entire weak cache");
    for (unsigned sweep = 0; sweep < before; ++sweep)
    {
        cache.PruneExpired(3);
    }
    Require(cache.Size() == 1 && live->view, "incremental cleanup discarded live texture state");
    live.reset();
    cache.PruneExpired();
    Require(cache.Size() == 0, "expired view metadata survived a complete cleanup sweep");
}
} // namespace

// Run texture lifetime and cache regression checks on the software D3D device.
int main()
{
    ComPtr<ID3D11Device> device;
    RequireD3D(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, nullptr));
    return test::Run({
        {"canonical texture view reuse across captures", [&] { CheckCanonicalViewReuse(*device.Get()); }},
        {"canonical view invalidation and bounded cleanup",
         [&] { CheckCanonicalViewInvalidation(*device.Get()); }},
        {"old host-view retirement failure", [&] { CheckRetirementFailure(*device.Get()); }},
        {"retained environment map", [&] { CheckRetainedView(*device.Get(), true); }},
        {"retained surface texture", [&] { CheckRetainedView(*device.Get(), false); }},
        {"unsupported texture views", [&] { CheckInvalidInputs(*device.Get()); }},
        {"texture resource and exposed-view identity", [&] { CheckTextureIdentity(*device.Get()); }},
    });
}
