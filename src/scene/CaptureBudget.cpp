// Retain unique scenery and aperture resources within the exterior capture budget.
#include "scene/CaptureBudget.h"
#include "scene/WindowMaterialPriority.h"
#include "core/PerformanceProfiler.h"
#include "windows/WindowPlacementGeometry.h"
#include <map>
#include <tuple>

namespace ws
{
namespace
{
// Return the bytes per 4x4 block for block-compressed texture formats.
unsigned CompressedBlockBytes(DXGI_FORMAT format)
{
    if ((format >= DXGI_FORMAT_BC1_TYPELESS && format <= DXGI_FORMAT_BC1_UNORM_SRGB) ||
        (format >= DXGI_FORMAT_BC4_TYPELESS && format <= DXGI_FORMAT_BC4_SNORM))
    {
        return 8;
    }
    if ((format >= DXGI_FORMAT_BC2_TYPELESS && format <= DXGI_FORMAT_BC3_UNORM_SRGB) ||
        (format >= DXGI_FORMAT_BC5_TYPELESS && format <= DXGI_FORMAT_BC5_SNORM) ||
        (format >= DXGI_FORMAT_BC6H_TYPELESS && format <= DXGI_FORMAT_BC7_UNORM_SRGB))
    {
        return 16;
    }
    return 0;
}

// Count the storage occupied by every mip and array slice of a retained texture.
std::uint64_t TextureBytes(const D3D11_TEXTURE2D_DESC& descriptor)
{
    const auto blockBytes = CompressedBlockBytes(descriptor.Format);
    unsigned bytesPerPixel = 4;
    if (descriptor.Format >= DXGI_FORMAT_R32G32B32A32_TYPELESS &&
        descriptor.Format <= DXGI_FORMAT_R32G32B32A32_SINT)
    {
        bytesPerPixel = 16;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R32G32B32_TYPELESS &&
             descriptor.Format <= DXGI_FORMAT_R32G32B32_SINT)
    {
        bytesPerPixel = 12;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R16G16B16A16_TYPELESS &&
             descriptor.Format <= DXGI_FORMAT_R32G32_SINT)
    {
        bytesPerPixel = 8;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R8_TYPELESS && descriptor.Format <= DXGI_FORMAT_A8_UNORM)
    {
        bytesPerPixel = 1;
    }
    else if (descriptor.Format >= DXGI_FORMAT_R8G8_TYPELESS && descriptor.Format <= DXGI_FORMAT_R16_SINT)
    {
        bytesPerPixel = 2;
    }
    std::uint64_t size = 0;
    unsigned mipWidth = descriptor.Width, mipHeight = descriptor.Height;
    for (unsigned level = 0; level < descriptor.MipLevels; ++level)
    {
        size += blockBytes
                    ? static_cast<std::uint64_t>((mipWidth + 3) / 4) * ((mipHeight + 3) / 4) * blockBytes
                    : static_cast<std::uint64_t>(mipWidth) * mipHeight * bytesPerPixel;
        mipWidth = std::max(1u, mipWidth / 2);
        mipHeight = std::max(1u, mipHeight / 2);
    }
    return size * descriptor.ArraySize * descriptor.SampleDesc.Count;
}

// Measure a retained 2D resource by its allocation descriptor.
std::uint64_t TextureBytes(ID3D11Resource* resource)
{
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC descriptor{};
    texture->GetDesc(&descriptor);
    return TextureBytes(descriptor);
}
struct Budget
{
    DeferredContainer<std::unordered_set<ID3D11Resource*>> retained;
    DeferredContainer<std::unordered_set<const TransformTrack*>> tracks;
    DeferredContainer<std::unordered_map<ID3D11Resource*, std::uint64_t>> sizes;
    std::vector<ID3D11Resource*> addedResources;
    std::vector<const TransformTrack*> addedTracks;

    // Keep large accounting indices out of synchronous coroutine destruction.
    explicit Budget(DeferredReleaseQueue* retirement)
        : retained(retirement), tracks(retirement), sizes(retirement)
    {
    }

    // Remove allocations tentatively charged to a retention attempt.
    IncrementalTask RollBack()
    {
        for (auto* resource : addedResources)
        {
            co_await IncrementalTask::Pause{};
            retained.Get().erase(resource);
        }
        for (auto* track : addedTracks)
        {
            co_await IncrementalTask::Pause{};
            tracks.Get().erase(track);
        }
        addedResources.clear();
        addedTracks.clear();
    }

    // Count each GPU allocation once across all retained draws.
    std::uint64_t Cost(ID3D11Resource* resource)
    {
        if (!resource || retained.Get().contains(resource))
        {
            return 0;
        }
        const auto [entry, inserted] = sizes.Get().try_emplace(resource, 0);
        if (inserted)
        {
            D3D11_RESOURCE_DIMENSION type{};
            resource->GetType(&type);
            if (type == D3D11_RESOURCE_DIMENSION_BUFFER)
            {
                D3D11_BUFFER_DESC buffer{};
                static_cast<ID3D11Buffer*>(resource)->GetDesc(&buffer);
                entry->second = buffer.ByteWidth;
            }
            else
            {
                entry->second = TextureBytes(resource);
            }
        }
        return entry->second;
    }
};

// Identify the allocation behind an optional texture view.
ComPtr<ID3D11Resource> Resource(ID3D11ShaderResourceView* view)
{
    ComPtr<ID3D11Resource> resource;
    if (view)
    {
        view->GetResource(&resource);
    }
    return resource;
}

// Copy authored mips into an independent allocation that can outlive the source texture.
ComPtr<ID3D11ShaderResourceView> CopyCoarseMips(ID3D11Resource& resource,
                                              D3D11_SHADER_RESOURCE_VIEW_DESC view,
                                              std::uint64_t availableBytes,
                                              RE::BSGraphics::Renderer* renderer,
                                              unsigned minimumDimension = 1, unsigned maxDimension = 128)
{
    ComPtr<ID3D11Texture2D> source;
    if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
        FAILED(resource.QueryInterface(IID_PPV_ARGS(&source))))
    {
        return {};
    }
    D3D11_TEXTURE2D_DESC sourceDesc{};
    source->GetDesc(&sourceDesc);
    if (sourceDesc.ArraySize != 1 || sourceDesc.SampleDesc.Count != 1)
    {
        return {};
    }
    const auto firstMip = view.Texture2D.MostDetailedMip;
    const auto endMip = firstMip + std::min(view.Texture2D.MipLevels, sourceDesc.MipLevels - firstMip);
    const bool compressed = CompressedBlockBytes(sourceDesc.Format) != 0;
    for (unsigned mip = firstMip; mip < endMip; ++mip)
    {
        const auto width = std::max(1u, sourceDesc.Width >> mip);
        const auto height = std::max(1u, sourceDesc.Height >> mip);
        if (std::max(width, height) < minimumDimension)
        {
            break;
        }
        if (width > maxDimension || height > maxDimension || (compressed && (width % 4 || height % 4)))
        {
            continue;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = endMip - mip;
        desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = sourceDesc.Format;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (TextureBytes(desc) > availableBytes)
        {
            continue;
        }
        view.Texture2D = {0, desc.MipLevels};

        ComPtr<ID3D11Device> device;
        resource.GetDevice(&device);
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> coarse;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)) ||
            FAILED(device->CreateShaderResourceView(texture.Get(), &view, &coarse)))
        {
            return {};
        }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        // The game can use the immediate context concurrently with the outdoor capture tick.
        if (renderer)
        {
            renderer->Lock();
        }
        for (unsigned level = 0; level < desc.MipLevels; ++level)
        {
            context->CopySubresourceRegion(texture.Get(), level, 0, 0, 0, source.Get(), mip + level, nullptr);
        }
        if (renderer)
        {
            renderer->Unlock();
        }
        return coarse;
    }
    return {};
}

// Supply a neutral diffuse color when an opaque surface has no usable coarse mip.
ComPtr<ID3D11ShaderResourceView> CreateNeutralDiffuse(ID3D11Device& device)
{
    constexpr std::uint32_t color = 0xffa0a0a0;
    const D3D11_SUBRESOURCE_DATA pixels{&color, sizeof(color), 0};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    if (SUCCEEDED(device.CreateTexture2D(&desc, &pixels, &texture)))
    {
        device.CreateShaderResourceView(texture.Get(), nullptr, &view);
    }
    return view;
}

struct StructureMaterials
{
    using TextureKey = std::tuple<ID3D11Resource*, DXGI_FORMAT, unsigned, unsigned>;
    DeferredContainer<std::map<TextureKey, ComPtr<ID3D11ShaderResourceView>>> coarse;
    DeferredContainer<std::map<TextureKey, ComPtr<ID3D11ShaderResourceView>>> sharper;
    DeferredContainer<std::map<ID3D11Device*, ComPtr<ID3D11ShaderResourceView>>> neutral;
    DeferredContainer<std::vector<Draw>> originals;
    RE::BSGraphics::Renderer* renderer;

    // Keep source identities valid through selection and retire replaced owners in slices.
    StructureMaterials(DeferredReleaseQueue* retirement, RE::BSGraphics::Renderer* renderer)
        : coarse(retirement), sharper(retirement), neutral(retirement), originals(retirement), renderer(renderer)
    {
    }

    // Reuse authored mip levels, including their alpha, for surfaces near the glass.
    void Sharpen(Draw& draw, const Draw& original, Budget& budget, Snapshot& snapshot, std::uint64_t limit,
                 unsigned maxDimension = 512, unsigned minimumDimension = 129)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        original.diffuse->GetDesc(&view);
        const auto source = Resource(original.diffuse.Get());
        const TextureKey key{source.Get(), view.Format, view.Texture2D.MostDetailedMip, view.Texture2D.MipLevels};
        const auto existing = sharper.Get().find(key);
        if (existing != sharper.Get().end())
        {
            draw.diffuse = existing->second;
            draw.diffuseSRGB = original.diffuseSRGB;
            return;
        }
        if (snapshot.retainedBytes >= limit)
        {
            return;
        }
        auto replacement = CopyCoarseMips(*source.Get(), view, limit - snapshot.retainedBytes, renderer,
                                          minimumDimension, maxDimension);
        if (!replacement)
        {
            return;
        }
        // The coarse allocation can still be shared with another wall. Keep its original charge.
        const auto resource = Resource(replacement.Get());
        snapshot.retainedBytes += budget.Cost(resource.Get());
        budget.retained.Get().insert(resource.Get());
        sharper.Get().emplace(key, replacement);
        draw.diffuse = replacement;
        draw.diffuseSRGB = original.diffuseSRGB;
    }

    // Keep the original mesh, transforms and cutout settings when reducing scenery materials.
    std::optional<Draw> Reduce(const Draw& draw, Budget& budget, std::uint64_t availableBytes)
    {
        // A whole object atlas cannot be reduced like a single wall texture.
        if (draw.objectLODGroup || draw.objectLODProxy || (draw.distant && !draw.landscape) ||
            draw.windowCandidate || draw.water || draw.decal || !draw.diffuse || draw.effect.x != 0 ||
            (draw.alphaBlend && (draw.structure || draw.landscape)))
        {
            return {};
        }
        const auto geometryBytes = budget.Cost(draw.vertices.Get()) +
                                   (draw.indices == draw.vertices ? 0 : budget.Cost(draw.indices.Get()));
        if (geometryBytes > availableBytes)
        {
            return {};
        }
        const auto textureBytes = availableBytes - geometryBytes;
        const auto source = Resource(draw.diffuse.Get());
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        draw.diffuse->GetDesc(&desc);
        if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
        {
            return {};
        }
        const TextureKey key{source.Get(), desc.Format, desc.Texture2D.MostDetailedMip, desc.Texture2D.MipLevels};
        ComPtr<ID3D11ShaderResourceView> diffuse;
        if (const auto entry = coarse.Get().find(key); entry != coarse.Get().end())
        {
            if (budget.Cost(Resource(entry->second.Get()).Get()) <= textureBytes)
            {
                diffuse = entry->second;
            }
        }
        else
        {
            const bool prop = !draw.structure && !draw.landscape;
            diffuse = CopyCoarseMips(*source.Get(), desc, textureBytes, renderer, 1, prop ? 512 : 128);
            if (diffuse)
            {
                coarse.Get().emplace(key, diffuse);
            }
        }
        const bool useNeutral = !diffuse;
        if (useNeutral)
        {
            // Small details need authored color. Only broad scenery can use a neutral silhouette.
            if (draw.distant || draw.surface.x >= 0 || !(draw.structure || draw.landscape))
            {
                return {};
            }
            ComPtr<ID3D11Device> device;
            source->GetDevice(&device);
            if (const auto entry = neutral.Get().find(device.Get()); entry != neutral.Get().end())
            {
                diffuse = entry->second;
            }
            else if (textureBytes >= 4)
            {
                diffuse = CreateNeutralDiffuse(*device.Get());
                neutral.Get().emplace(device.Get(), diffuse);
            }
            if (!diffuse)
            {
                return {};
            }
        }

        Draw reduced = draw;
        reduced.diffuse = std::move(diffuse);
        reduced.diffuseSRGB = draw.diffuseSRGB && !useNeutral;
        // Normal maps have their own owners and are budgeted after geometry selection.
        reduced.environment.Reset();
        reduced.palette.Reset();
        reduced.terrainNoise.Reset();
        reduced.detail.z = 0;
        reduced.landscapeLayers.reset();
        reduced.projectedSurface.reset();
        reduced.apertureEnvironmentMask.Reset();
        reduced.apertureGlow.Reset();
        reduced.apertureMaterialMask.Reset();
        reduced.textureOwners = decltype(reduced.textureOwners){};
        reduced.textureLeases = decltype(reduced.textureLeases){};
        return reduced;
    }
};

// Share compact normal maps across equivalent views while keeping source identities stable.
struct SceneryNormals
{
    using TextureKey = StructureMaterials::TextureKey;
    DeferredContainer<std::map<TextureKey, ComPtr<ID3D11ShaderResourceView>>> compact;
    DeferredContainer<std::vector<ComPtr<ID3D11Resource>>> sources;
    RE::BSGraphics::Renderer* renderer;

    // Retire temporary texture references incrementally, including on cancellation.
    SceneryNormals(DeferredReleaseQueue* retirement, RE::BSGraphics::Renderer* renderer)
        : compact(retirement), sources(retirement), renderer(renderer)
    {
    }

    // Charge a full allocation once, or copy its visible mip tail if the original cannot fit.
    bool Retain(Draw& draw, Budget& budget, Snapshot& snapshot, std::uint64_t limit,
                unsigned maxDimension = 128)
    {
        const auto source = Resource(draw.normal.Get());
        const auto available = limit - snapshot.retainedBytes;
        const auto cost = budget.Cost(source.Get());
        if (!cost)
        {
            return true;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        draw.normal->GetDesc(&view);
        const bool texture2D = view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
        const TextureKey key{source.Get(), view.Format, texture2D ? view.Texture2D.MostDetailedMip : 0,
                             texture2D ? view.Texture2D.MipLevels : 0};
        const auto existing = compact.Get().find(key);
        if (existing == compact.Get().end() && cost <= available)
        {
            snapshot.retainedBytes += cost;
            budget.retained.Get().insert(source.Get());
            return true;
        }
        if (!texture2D)
        {
            return false;
        }
        ComPtr<ID3D11ShaderResourceView> replacement;
        if (existing != compact.Get().end())
        {
            replacement = existing->second;
        }
        else
        {
            // Avoid spending upload time on nearly flat, tiny mip tails.
            replacement = CopyCoarseMips(*source.Get(), view, available, renderer, 32, maxDimension);
            if (!replacement)
            {
                return false;
            }
            const auto resource = Resource(replacement.Get());
            compact.Get().emplace(key, replacement);
            snapshot.retainedBytes += budget.Cost(resource.Get());
            budget.retained.Get().insert(resource.Get());
            sources.Get().push_back(source);
        }
        draw.normal = replacement;
        draw.normalLease.reset();
        draw.normalOwner.reset();
        return true;
    }
};

struct SceneryGroup
{
    std::vector<std::size_t> surfaces;
    float openingDistance{std::numeric_limits<float>::infinity()};
    bool retained{};
};

// Reject distant sheets that need a native shader pass or lack a usable texture or facing transform.
bool CanRenderDistantSurface(const Draw& draw)
{
    if (draw.water || (!draw.distant && !draw.objectLODProxy && !draw.objectLODGroup))
    {
        return true;
    }
    using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
    if (!draw.diffuse || !draw.hasUV || (draw.shaderFlags & static_cast<std::uint64_t>(Flag::kCloudLOD)))
    {
        return false;
    }
    if (!(draw.shaderFlags & static_cast<std::uint64_t>(Flag::kBillboard)))
    {
        return true;
    }
    // Both rigid and animated hierarchies can supply the camera-facing rotation.
    return std::ranges::any_of(draw.billboards, SupportedBillboard, &BillboardStep::mode) ||
           (draw.motion && std::ranges::any_of(draw.motion->nodes, SupportedBillboard, &MotionNode::billboard));
}

// Account for the draw's geometry, textures, and animation before retaining it.
bool RetainDraw(const Draw& draw, Budget& budget, Snapshot& snapshot, std::uint64_t limit, bool grouped)
{
    if (!CanRenderDistantSurface(draw))
    {
        return false;
    }
    profiling::Scope accounting(profiling::Phase::ResourceAccounting);
    const auto diffuse = Resource(draw.diffuse.Get());
    const auto environment = Resource(draw.environment.Get());
    const auto palette = Resource(draw.palette.Get());
    const auto noise = Resource(draw.terrainNoise.Get());
    const auto normal = Resource(draw.windowCandidate ? draw.normal.Get() : nullptr);
    const auto environmentMask = Resource(draw.apertureEnvironmentMask.Get());
    const auto glow = Resource(draw.apertureGlow.Get());
    const auto materialMask = Resource(draw.apertureMaterialMask.Get());
    const auto waterFirst = Resource(draw.water ? draw.water->normals[0].Get() : nullptr);
    const auto waterSecond = Resource(draw.water ? draw.water->normals[1].Get() : nullptr);
    const auto waterThird = Resource(draw.water ? draw.water->normals[2].Get() : nullptr);
    std::array<ID3D11Resource*, 29> inputs{
        draw.vertices.Get(), draw.indices.Get(), diffuse.Get(),         environment.Get(), palette.Get(),
        noise.Get(),         normal.Get(),       environmentMask.Get(), glow.Get(),        materialMask.Get(),
        waterFirst.Get(),    waterSecond.Get(),  waterThird.Get()};
    std::array<ComPtr<ID3D11Resource>, 12> landscapeResources;
    std::array<ComPtr<ID3D11Resource>, 4> projectedResources;
    if (draw.projectedSurface)
    {
        for (unsigned index = 0; index < projectedResources.size(); ++index)
        {
            projectedResources[index] = Resource(draw.projectedSurface->textures[index].Get());
            inputs[index + 25] = projectedResources[index].Get();
        }
    }
    if (draw.landscapeLayers)
    {
        for (unsigned index = 0; index < 6; ++index)
        {
            landscapeResources[index] = Resource(draw.landscapeLayers->diffuse[index].Get());
            landscapeResources[index + 6] = Resource(draw.landscapeLayers->normal[index].Get());
        }
        for (unsigned index = 0; index < landscapeResources.size(); ++index)
        {
            inputs[index + 13] = landscapeResources[index].Get();
        }
    }
    std::uint64_t cost = draw.textureOwners.size() * sizeof(RE::NiPointer<RE::NiSourceTexture>) +
                         draw.textureLeases.capacity() * sizeof(TextureLease) +
                         draw.animation.size() * sizeof(EffectCurve) +
                         draw.billboards.size() * sizeof(BillboardStep);
    for (const auto& curve : draw.animation)
    {
        cost += curve.samples.size() * sizeof(float);
    }
    if (draw.water)
    {
        cost += sizeof(WaterSurface);
    }
    if (draw.landscapeLayers)
    {
        cost += sizeof(LandscapeSurface);
    }
    if (draw.projectedSurface)
    {
        cost += sizeof(ProjectedSurface);
    }
    if (draw.motion)
    {
        cost += sizeof(ObjectMotion) + draw.motion->nodes.size() * sizeof(MotionNode) +
                draw.motion->bones.size() * sizeof(SkinBone);
        for (const auto& node : draw.motion->nodes)
        {
            if (node.track && !budget.tracks.Get().contains(node.track.get()))
            {
                cost += sizeof(TransformTrack) + node.track->samples.capacity() * sizeof(TransformSample);
            }
        }
    }
    for (auto it = inputs.begin(); it != inputs.end(); ++it)
    {
        if (std::find(inputs.begin(), it, *it) == it)
        {
            cost += budget.Cost(*it);
        }
    }
    if (snapshot.retainedBytes + cost > limit)
    {
        return false;
    }
    snapshot.retainedBytes += cost;
    if (draw.motion)
    {
        for (const auto& node : draw.motion->nodes)
        {
            if (node.track && budget.tracks.Get().insert(node.track.get()).second && grouped)
            {
                budget.addedTracks.push_back(node.track.get());
            }
        }
    }
    for (auto* input : inputs)
    {
        if (input && budget.retained.Get().insert(input).second && grouped)
        {
            budget.addedResources.push_back(input);
        }
    }
    return true;
}

// Retain the data needed by window readback, keeping material inputs for automatic masks.
Draw MakePlacementDraw(const Draw& source)
{
    if (source.windowCandidate && source.autoAperture && source.hasUV)
    {
        auto draw = source;
        draw.probeVertices.Reset();
        draw.probeIndices.Reset();
        return draw;
    }
    Draw draw;
    draw.vertices = source.vertices;
    draw.indices = source.indices;
    draw.ranges = source.ranges;
    draw.world = source.world;
    draw.center = source.center;
    draw.radius = source.radius;
    draw.count = source.count;
    draw.stride = source.stride;
    draw.fullPrecision = source.fullPrecision;
    draw.hasUV = source.hasUV;
    draw.uvOffset = source.uvOffset;
    draw.uvTransform = source.uvTransform;
    draw.clampMode = source.clampMode;
    draw.surface = source.surface;
    draw.windowCandidate = source.windowCandidate;
    draw.autoAperture = source.autoAperture;
    draw.aperture = source.aperture;
    draw.structure = source.structure;
    draw.facadeDetail = source.facadeDetail;
    draw.owner = source.owner;
    draw.glazingHost = source.glazingHost;
    draw.model = source.model;
    draw.shape = source.shape;
    draw.texture = source.texture;
    return draw;
}

// Reserve matching inputs before scenery selection, charging shared allocations only once.
IncrementalTask RetainPlacementGeometry(Snapshot& snapshot, Budget& budget, std::uint64_t limit,
                                        DeferredReleaseQueue* retirement)
{
    if (snapshot.shells.empty())
    {
        co_return;
    }
    auto& evidence = snapshot.placementGeometry.emplace();
    DeferredContainer<std::unordered_set<RE::FormID>> shellOwners(retirement), entranceOwners(retirement);
    for (const auto& shell : snapshot.shells)
    {
        co_await IncrementalTask::Pause{};
        shellOwners.Get().insert(shell.owner);
    }
    for (const auto& door : snapshot.doors)
    {
        co_await IncrementalTask::Pause{};
        if (door.host)
        {
            entranceOwners.Get().insert(door.host);
        }
    }
    std::vector<const Draw*> windows;
    // Keep measured windows and walls at nearby entrances ahead of optional neighborhood context.
    for (const bool atEntrance : {true, false})
    {
        for (const auto& draw : snapshot.geometry)
        {
            co_await IncrementalTask::Pause{};
            const auto owner = draw.glazingHost ? draw.glazingHost : draw.owner;
            if (atEntrance != entranceOwners.Get().contains(owner) ||
                (!draw.windowCandidate && (!shellOwners.Get().contains(owner) || !IsOpaqueFacadeDraw(draw))))
            {
                continue;
            }
            auto input = MakePlacementDraw(draw);
            if (RetainDraw(input, budget, snapshot, limit, false))
            {
                evidence.push_back(std::move(input));
                if (draw.windowCandidate)
                {
                    windows.push_back(&draw);
                }
            }
            else if (owner)
            {
                snapshot.incompletePlacementOwners.insert(owner);
            }
        }
    }
    for (const auto& draw : snapshot.geometry)
    {
        co_await IncrementalTask::Pause{};
        if (!IsFacadeDetailDraw(draw) || (IsOpaqueFacadeDraw(draw) && shellOwners.Get().contains(draw.owner)))
        {
            continue;
        }
        const auto nearGlazing = [&](const Draw* window)
        {
            // Conservatively enclose the reveal search around any pane in the captured window mesh.
            const auto reach = window->radius + 2 * draw.radius + 64;
            return Distance2(draw.center, window->center) <= reach * reach;
        };
        if (std::ranges::any_of(windows, nearGlazing))
        {
            auto input = MakePlacementDraw(draw);
            if (RetainDraw(input, budget, snapshot, limit, false))
            {
                evidence.push_back(std::move(input));
            }
        }
    }
}
} // namespace

// Choose which scenery to keep and account for any optional normal maps.
IncrementalTask RetainWithinBudgetIncrementally(Snapshot& snapshot, const Config& settings,
                                               DeferredReleaseQueue* retirement,
                                               RE::BSGraphics::Renderer* renderer)
{
    std::vector<std::size_t> retained;
    Budget budget(retirement);
    StructureMaterials structureMaterials(retirement, renderer);
    const auto limit = static_cast<std::uint64_t>(settings.maxRetainedMiB) * 1024 * 1024;
    co_await RetainPlacementGeometry(snapshot, budget, limit / 2, retirement);
    const auto placementBytes = snapshot.retainedBytes;
    const auto sceneryBytes = limit - placementBytes;
    const auto candidates = snapshot.geometry.size();
    retained.reserve(std::min<std::size_t>(candidates, settings.maxDraws));
    std::vector<bool> selected(candidates);
    DeferredContainer<std::unordered_set<RE::FormID>> retainedSupported(retirement), retainedCovered(retirement);
    auto& supported = retainedSupported.Get();
    auto& covered = retainedCovered.Get();
    DeferredContainer<std::unordered_map<RE::FormID, SceneryGroup>> retainedFacades(retirement);
    auto& facades = retainedFacades.Get();
    std::vector<SceneryGroup*> facadeOrder, objectLODOrder;
    DeferredContainer<std::unordered_map<unsigned, SceneryGroup>> retainedObjectLODs(retirement);
    auto& objectLODs = retainedObjectLODs.Get();
    DeferredContainer<std::unordered_map<RE::FormID, RE::FormID>> retainedMounts(retirement);
    auto& mounts = retainedMounts.Get();
    DeferredContainer<std::unordered_map<unsigned, std::vector<std::size_t>>> retainedSkinGroups(retirement);
    auto& skinGroups = retainedSkinGroups.Get();
    WindowMaterialPriority views;
    for (const auto& door : snapshot.doors)
    {
        co_await IncrementalTask::Pause{};
        views.ConsiderEntrance(door, snapshot.origin);
    }
    for (const auto& shell : snapshot.shells)
    {
        co_await IncrementalTask::Pause{};
        views.ConsiderShell(shell);
    }
    for (const auto& entry : snapshot.missingStructures)
    {
        co_await IncrementalTask::Pause{};
        facades.try_emplace(entry.owner);
    }
    for (std::size_t index = 0; index < candidates; ++index)
    {
        co_await IncrementalTask::Pause{};
        const auto& draw = snapshot.geometry[index];
        if (draw.windowCandidate && !draw.distant)
        {
            views.IncludeWindow(draw.glazingHost ? draw.glazingHost : draw.owner, draw.center, draw.radius);
        }
        if (draw.structure)
        {
            supported.insert(draw.owner);
            auto& facade = facades[draw.owner];
            if (facade.surfaces.empty())
            {
                facadeOrder.push_back(&facade);
            }
            facade.surfaces.push_back(index);
        }
        if (draw.objectLODGroup)
        {
            auto& block = objectLODs[draw.objectLODGroup];
            if (block.surfaces.empty())
            {
                objectLODOrder.push_back(&block);
            }
            block.surfaces.push_back(index);
        }
        if (draw.glazingHost)
        {
            facades.try_emplace(draw.glazingHost);
            if (draw.owner)
            {
                mounts.try_emplace(draw.owner, draw.glazingHost);
            }
        }
        if (draw.skinGroup)
        {
            skinGroups[draw.skinGroup].push_back(index);
        }
    }
    // Use the entrance associations already resolved from the captured building bounds.
    for (const auto* entrances : {&snapshot.doors, &snapshot.buildingEntrances})
    {
        for (const auto& entrance : *entrances)
        {
            co_await IncrementalTask::Pause{};
            if (entrance.host && entrance.exterior && entrance.host != entrance.exterior)
            {
                facades.try_emplace(entrance.host);
                mounts.try_emplace(entrance.exterior, entrance.host);
            }
        }
    }
    // Rank complete structures and individual props together regardless of outdoor camera order.
    struct NearbyCandidate
    {
        float distance;
        std::size_t index;
    };
    constexpr float foregroundRange = 1024.f;
    std::vector<NearbyCandidate> nearby;
    // Mounted windows, doors, and their companion meshes depend on the same captured building.
    std::vector<const SceneryGroup*> dependencies(candidates);
    for (std::size_t index = 0; index < candidates; ++index)
    {
        co_await IncrementalTask::Pause{};
        const auto& draw = snapshot.geometry[index];
        // All openings are known now. One close surface promotes the entire structure.
        if (draw.structure)
        {
            auto& facade = facades.at(draw.owner);
            if (!draw.distant)
            {
                facade.openingDistance = std::min(facade.openingDistance,
                                                  views.OpeningDistance(draw.center, draw.radius));
            }
            continue;
        }
        if (draw.landscape || draw.water ||
            (draw.distant && draw.objectLODProxy && !draw.windowCandidate))
        {
            continue;
        }
        if (!draw.distant && !draw.windowCandidate && !draw.objectLODGroup && !draw.decal)
        {
            const float distance = views.OpeningDistance(draw.center, draw.radius);
            if (distance <= foregroundRange)
            {
                nearby.push_back({distance, index});
            }
        }
        auto host = draw.glazingHost ? draw.glazingHost : draw.owner;
        if (!draw.glazingHost)
        {
            if (const auto mount = mounts.find(draw.owner); mount != mounts.end())
            {
                host = mount->second;
            }
        }
        if (const auto facade = facades.find(host); host && facade != facades.end())
        {
            dependencies[index] = &facade->second;
        }
    }
    for (const auto* facade : facadeOrder)
    {
        co_await IncrementalTask::Pause{};
        if (facade->openingDistance <= foregroundRange)
        {
            nearby.push_back({facade->openingDistance, facade->surfaces.front()});
        }
    }
    // Break equal distances by capture order so shared surfaces remain deterministic.
    co_await SortIncrementally(nearby, [](const NearbyCandidate& left, const NearbyCandidate& right)
    {
        return std::tie(left.distance, left.index) < std::tie(right.distance, right.index);
    });
    // Unassociated scenery can be considered independently of the building groups.
    const auto hasSupport = [&](std::size_t index)
    { return !dependencies[index] || dependencies[index]->retained; };
    using Rank = WindowMaterialPriority::Rank;
    std::array<std::vector<Draw*>, 3> simplifiedFacades;
    std::vector<std::pair<Draw*, std::size_t>> directWalls;
    struct ForegroundMaterial
    {
        Draw* draw;
        std::size_t original;
        float distance;
        bool adjacentWall;
    };
    std::vector<ForegroundMaterial> foreground;
    // Publish a smaller material with the unchanged geometry and retire its full-detail owners.
    const auto keepMaterial = [&](Draw& draw, Draw&& reduced)
    {
        if (!draw.distant && !draw.landscape)
        {
            const auto rank = views.Classify(draw.center, draw.radius, false);
            const auto distance = views.OpeningDistance(draw.center, draw.radius);
            const bool adjacentWall = draw.structure && (views.IsHost(draw.owner) || distance <= 128.f);
            const auto original = structureMaterials.originals.Get().size();
            if (adjacentWall || (distance <= foregroundRange && (distance <= 128.f || rank != Rank::Behind)))
            {
                foreground.push_back({&draw, original, distance, adjacentWall});
            }
            if (draw.structure && draw.normal)
            {
                simplifiedFacades[static_cast<std::size_t>(rank)].push_back(&draw);
            }
            if (draw.structure && (adjacentWall || rank == Rank::Direct) && draw.surface.x < 0)
            {
                directWalls.emplace_back(&draw, original);
            }
        }
        structureMaterials.originals.Get().push_back(std::exchange(draw, std::move(reduced)));
    };
    // Record a selected draw and update broad structure coverage.
    const auto keep = [&](std::size_t index)
    {
        auto& draw = snapshot.geometry[index];
        selected[index] = true;
        if (draw.structure)
        {
            covered.insert(draw.owner);
        }
        retained.push_back(index);
    };
    // Reserve every surface of a structure or baked LOD block before publishing any part of it.
    const auto retainGroup = [&](SceneryGroup& group, std::uint64_t maxBytes, bool simplify)
        -> IncrementalTask
    {
        const auto before = snapshot.retainedBytes;
        DeferredContainer<std::vector<std::pair<std::size_t, Draw>>> replacements(retirement);
        for (const auto index : group.surfaces)
        {
            co_await IncrementalTask::Pause{};
            const auto& draw = snapshot.geometry[index];
            if (simplify && (budget.Cost(Resource(draw.diffuse.Get()).Get()) != 0 || draw.projectedSurface))
            {
                auto reduced = structureMaterials.Reduce(draw, budget, maxBytes - snapshot.retainedBytes);
                if (reduced && RetainDraw(*reduced, budget, snapshot, maxBytes, true))
                {
                    replacements.Get().emplace_back(index, std::move(*reduced));
                    continue;
                }
            }
            if (!RetainDraw(draw, budget, snapshot, maxBytes, true))
            {
                co_await budget.RollBack();
                snapshot.retainedBytes = before;
                co_return;
            }
        }
        for (auto& [index, reduced] : replacements.Get())
        {
            co_await IncrementalTask::Pause{};
            keepMaterial(snapshot.geometry[index], std::move(reduced));
        }
        for (const auto index : group.surfaces)
        {
            co_await IncrementalTask::Pause{};
            keep(index);
        }
        group.retained = true;
        budget.addedResources.clear();
        budget.addedTracks.clear();
    };
    const auto foregroundBytes = sceneryBytes / 8;
    enum class FacadePass { Host, SharedFull, SharedReduced, Remaining };
    // Give foreground groups a fair full-material trial, then let compact geometry use the remaining space.
    const auto retainFacades = [&](FacadePass pass) -> IncrementalTask
    {
        for (auto* facade : facadeOrder)
        {
            co_await IncrementalTask::Pause{};
            if (retained.size() >= settings.maxDraws)
            {
                break;
            }
            if (facade->retained || facade->surfaces.size() > settings.maxDraws - retained.size())
            {
                continue;
            }
            const auto owner = snapshot.geometry[facade->surfaces.front()].owner;
            if (pass == FacadePass::Host && !views.IsHost(owner))
            {
                continue;
            }
            auto maxBytes = limit;
            if (pass != FacadePass::Remaining)
            {
                maxBytes = snapshot.retainedBytes + (limit - snapshot.retainedBytes) /
                               (supported.size() - covered.size());
            }
            co_await retainGroup(*facade, maxBytes, false);
            if (!facade->retained && pass != FacadePass::SharedFull)
            {
                co_await retainGroup(*facade, pass == FacadePass::SharedReduced ? maxBytes : limit, true);
            }
        }
    };
    // Preserve each complete object's atlas and cutouts or omit the block. Retry with spare capacity later.
    const auto retainObjectLODs = [&](unsigned maxDraws, std::uint64_t maxBytes) -> IncrementalTask
    {
        for (auto* block : objectLODOrder)
        {
            co_await IncrementalTask::Pause{};
            if (retained.size() >= maxDraws || snapshot.retainedBytes > maxBytes)
            {
                break;
            }
            if (!block->retained && block->surfaces.size() <= maxDraws - retained.size())
            {
                co_await retainGroup(*block, maxBytes, false);
            }
        }
    };
    // Retain scenery independently of the structure groups, respecting any attachment dependencies.
    const auto retainPass = [&](auto matches, unsigned maxDraws, std::uint64_t maxBytes,
                                bool simplifyMaterials = false, bool byWindowDistance = false) -> IncrementalTask
    {
        const auto count = byWindowDistance ? nearby.size() : candidates;
        for (size_t position = 0; position < count; ++position)
        {
            co_await IncrementalTask::Pause{};
            if (retained.size() >= maxDraws || snapshot.retainedBytes > maxBytes)
            {
                break;
            }
            const auto index = byWindowDistance ? nearby[position].index : position;
            auto& draw = snapshot.geometry[index];
            if (byWindowDistance && draw.structure && !selected[index])
            {
                auto& facade = facades.at(draw.owner);
                if (facade.surfaces.size() <= maxDraws - retained.size())
                {
                    const auto share = (maxBytes - snapshot.retainedBytes) / (supported.size() - covered.size());
                    co_await retainGroup(facade, snapshot.retainedBytes + share, false);
                    if (!facade.retained)
                    {
                        co_await retainGroup(facade, maxBytes, true);
                    }
                }
                continue;
            }
            if (selected[index] || draw.structure || draw.objectLODGroup || !matches(draw) || !hasSupport(index))
            {
                continue;
            }
            if (!draw.skinGroup)
            {
                // Try a compact authored texture before one expensive prop crowds out its neighbors.
                const auto remaining = maxBytes - snapshot.retainedBytes;
                const bool preferCompact = byWindowDistance && draw.diffuse &&
                    budget.Cost(Resource(draw.diffuse.Get()).Get()) > remaining / (count - position);
                if (!preferCompact && RetainDraw(draw, budget, snapshot, maxBytes, false))
                {
                    keep(index);
                }
                else if (simplifyMaterials && (draw.landscape || byWindowDistance))
                {
                    auto reduced = structureMaterials.Reduce(draw, budget, remaining);
                    if (reduced && RetainDraw(*reduced, budget, snapshot, maxBytes, false))
                    {
                        keepMaterial(draw, std::move(*reduced));
                        keep(index);
                    }
                    else if (preferCompact && RetainDraw(draw, budget, snapshot, maxBytes, false))
                    {
                        keep(index);
                    }
                }
                continue;
            }
            const auto& group = skinGroups.at(draw.skinGroup);
            if ((!byWindowDistance && index != group.front()) || group.size() > maxDraws - retained.size())
            {
                continue;
            }
            const auto before = snapshot.retainedBytes;
            const bool fits = std::all_of(
                group.begin(), group.end(), [&](std::size_t part)
                { return hasSupport(part) && RetainDraw(snapshot.geometry[part], budget, snapshot, maxBytes, true); });
            if (fits)
            {
                for (const auto part : group)
                {
                    keep(part);
                }
                budget.addedResources.clear();
                budget.addedTracks.clear();
            }
            else
            {
                co_await budget.RollBack();
                snapshot.retainedBytes = before;
            }
        }
    };
    if (!nearby.empty())
    {
        co_await retainFacades(FacadePass::Host);
        // Mounted glazing becomes eligible only after its supporting shell is retained.
        co_await retainPass([&](const Draw& draw)
        {
            return draw.windowCandidate && !draw.distant &&
                   views.IsHost(draw.glazingHost ? draw.glazingHost : draw.owner);
        }, settings.maxDraws, limit);
        const auto firstNearby = retained.size();
        co_await retainPass([](const Draw&) { return true; }, settings.maxDraws, limit, true, true);
        // Keep submission and blending in capture order after deciding which draws fit.
        std::vector<std::size_t> submission;
        for (auto position = firstNearby; position < retained.size(); ++position)
        {
            co_await IncrementalTask::Pause{};
            submission.push_back(retained[position]);
        }
        co_await SortIncrementally(submission, std::less<>{});
        for (std::size_t i = 0; i < submission.size(); ++i)
        {
            co_await IncrementalTask::Pause{};
            retained[firstNearby + i] = submission[i];
        }
    }
    // Secure nearby geometry first, then spend the existing material allowance before distant scenery.
    co_await SortIncrementally(foreground, [](const ForegroundMaterial& left, const ForegroundMaterial& right)
    {
        return left.distance < right.distance;
    });
    SceneryNormals normals(retirement, renderer);
    const auto foregroundLimit = std::min(limit, snapshot.retainedBytes + foregroundBytes);
    const auto colorLimit = foregroundLimit - (foregroundLimit - snapshot.retainedBytes) / 3;
    for (const auto& entry : foreground)
    {
        co_await IncrementalTask::Pause{};
        // Props can already have a 512-pixel copy. Leave smaller upgrades to the ordinary wall pass.
        const unsigned minimum = entry.adjacentWall ? 129 : 513;
        structureMaterials.Sharpen(*entry.draw, structureMaterials.originals.Get()[entry.original],
                                   budget, snapshot, colorLimit, 2048, minimum);
    }
    for (const auto& entry : foreground)
    {
        co_await IncrementalTask::Pause{};
        if (entry.draw->normal)
        {
            constexpr std::uint64_t perNormal = 2 * 1024 * 1024;
            const auto normalLimit = std::min(foregroundLimit, snapshot.retainedBytes + perNormal);
            normals.Retain(*entry.draw, budget, snapshot, normalLimit, 1024);
        }
    }
    // Reserve skyline capacity from the space left after the immediate surroundings.
    const auto skylineStart = static_cast<unsigned>(retained.size());
    const auto skylineBytes = snapshot.retainedBytes;
    const auto freeDraws = settings.maxDraws - skylineStart;
    const auto freeBytes = limit - skylineBytes;
    const auto distant = [](const Draw& draw) { return draw.distant; };
    co_await retainPass([](const Draw& draw) { return draw.distant && draw.water; },
                        skylineStart + std::min(freeDraws, std::max(1u, freeDraws / 16)),
                        skylineBytes + freeBytes / 16);
    const auto skylineDrawLimit = skylineStart + freeDraws / 4;
    const auto skylineByteLimit = skylineBytes + freeBytes / 4;
    co_await retainPass([](const Draw& draw) { return draw.distant && draw.landscape; },
                        skylineDrawLimit, skylineByteLimit, true);
    co_await retainObjectLODs(skylineDrawLimit, skylineByteLimit);
    co_await retainPass(distant, skylineDrawLimit, skylineByteLimit);
    // Keep facade windows and nearby terrain and water ahead of ordinary detail.
    const auto localEssential = [](const Draw& draw)
    { return !draw.distant && (draw.windowCandidate || draw.landscape || draw.water); };
    if (!supported.empty())
    {
        // Share the remaining capacity with buildings before layered terrain can fill it.
        const auto firstDrawLimit = retained.size() + (settings.maxDraws - retained.size()) / 2;
        const auto firstByteLimit = snapshot.retainedBytes + (limit - snapshot.retainedBytes) / 2;
        co_await retainPass(localEssential, static_cast<unsigned>(firstDrawLimit), firstByteLimit, true);
        co_await retainFacades(FacadePass::SharedFull);
        co_await retainFacades(FacadePass::SharedReduced);
        co_await retainFacades(FacadePass::Remaining);
    }
    co_await retainPass(localEssential, settings.maxDraws, limit, true);
    co_await retainObjectLODs(settings.maxDraws, limit);
    // Small moving features can still be prominent through a window. Give the
    // closest ones a bounded share of the space left after static essentials.
    const auto motionDrawLimit =
        std::min<std::size_t>(settings.maxDraws, retained.size() + settings.maxDraws / 32);
    const auto motionByteLimit = std::min(limit, snapshot.retainedBytes + limit / 32);
    co_await retainPass([](const Draw& draw) { return !draw.distant && draw.motion; },
                        static_cast<unsigned>(motionDrawLimit), motionByteLimit);
    // Give simplified local walls a small share before optional clutter consumes the last bytes.
    const auto facadeLimit = std::min(limit, snapshot.retainedBytes + sceneryBytes / 64);
    // Optional scenery can fill every last byte. Use at most half the existing wall allowance
    // for direct-view diffuse detail, leaving the rest for normals and returning unused space.
    const auto directLimit = snapshot.retainedBytes + (facadeLimit - snapshot.retainedBytes) / 2;
    for (const auto& [wall, original] : directWalls)
    {
        co_await IncrementalTask::Pause{};
        structureMaterials.Sharpen(*wall, structureMaterials.originals.Get()[original], budget, snapshot,
                                   directLimit);
    }
    for (const auto& walls : simplifiedFacades)
    {
        for (auto* draw : walls)
        {
            co_await IncrementalTask::Pause{};
            // Spread the allowance across materials even when the first texture is very large.
            constexpr std::uint64_t perMap = 96 * 1024;
            normals.Retain(*draw, budget, snapshot, std::min(facadeLimit, snapshot.retainedBytes + perMap));
        }
    }
    co_await retainPass([](const Draw& draw) { return !draw.distant; }, settings.maxDraws, limit);
    co_await retainPass(distant, settings.maxDraws, limit, true);
    // Retry unfunded walls after geometry selection. Leave at least half the slack for normals.
    const auto upgradeLimit = snapshot.retainedBytes + (limit - snapshot.retainedBytes) / 2;
    for (const auto& [wall, original] : directWalls)
    {
        co_await IncrementalTask::Pause{};
        structureMaterials.Sharpen(*wall, structureMaterials.originals.Get()[original], budget, snapshot,
                                   upgradeLimit);
    }
    // Lower coarse vertices only where retained detailed quadrants can cover them.
    for (const auto index : retained)
    {
        co_await IncrementalTask::Pause{};
        const auto& draw = snapshot.geometry[index];
        if (draw.distant && draw.landscape && draw.terrainLODRange.z > 0 && draw.terrainLODRange.w > 0)
        {
            auto& coverage = snapshot.terrainCoverage;
            const auto firstPatch = [](float center, float extent)
            {
                const auto halfMask = TerrainPatch::width * (TerrainCoverage::side / 2);
                return static_cast<int>(std::floor((center - std::min(extent, halfMask)) / TerrainPatch::width));
            };
            coverage.origin = {firstPatch(draw.terrainLODRange.x, draw.terrainLODRange.z),
                               firstPatch(draw.terrainLODRange.y, draw.terrainLODRange.w)};
            coverage.active = 1;
            break;
        }
    }
    if (snapshot.terrainCoverage.active)
    {
        for (const auto index : retained)
        {
            co_await IncrementalTask::Pause{};
            if (const auto& patch = snapshot.geometry[index].terrainPatch)
            {
                snapshot.terrainCoverage.Include(*patch);
            }
        }
    }
    snapshot.supportedStructures = supported.size();
    snapshot.retainedStructures = covered.size();
    std::erase_if(snapshot.missingStructures,
                  [&](const auto& entry) { return covered.contains(entry.owner); });
    for (auto& entry : snapshot.missingStructures)
    {
        entry.hadCandidate = supported.contains(entry.owner);
    }
    // Preserve diffuse scenery first. Normal maps on exterior glass have
    // already been charged above because aperture analysis uses them.
    std::array<std::vector<std::size_t>, 4> normalOrder;
    for (const auto index : retained)
    {
        co_await IncrementalTask::Pause{};
        const auto& draw = snapshot.geometry[index];
        if (!draw.windowCandidate && draw.normal)
        {
            const auto rank = views.Classify(draw.center, draw.radius, draw.distant);
            normalOrder[static_cast<std::size_t>(rank)].push_back(index);
        }
    }
    for (const auto& group : normalOrder)
    {
        for (const auto index : group)
        {
            auto& draw = snapshot.geometry[index];
            co_await IncrementalTask::Pause{};
            if (normals.Retain(draw, budget, snapshot, limit))
            {
                continue;
            }
            // Budget caches allocation addresses until all replacement textures have been created.
            normals.sources.Get().push_back(Resource(draw.normal.Get()));
            draw.normal.Reset();
            draw.normalLease.reset();
            draw.normalOwner.reset();
            ++snapshot.omittedNormalMaps;
        }
    }
    // Move only selected draws, once, into the final allocation. Cancellation transfers
    // the partially built output to the same gradual release queue as the input.
    DeferredContainer<std::vector<Draw>> compact(retirement);
    auto& output = compact.Get();
    output.reserve(retained.size());
    for (const auto index : retained)
    {
        co_await IncrementalTask::Pause{};
        output.push_back(std::move(snapshot.geometry[index]));
    }
    while (!snapshot.geometry.empty())
    {
        co_await IncrementalTask::Pause{};
        snapshot.geometry.pop_back();
    }
    snapshot.geometry.swap(output);
}
// Run the production budgeting operation to completion for offline callers and component fixtures.
void RetainWithinBudget(Snapshot& snapshot, const Config& settings)
{
    auto task = RetainWithinBudgetIncrementally(snapshot, settings);
    while (task.Resume())
    {
    }
}
} // namespace ws
