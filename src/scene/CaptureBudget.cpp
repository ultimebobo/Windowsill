// Retain unique scenery and aperture resources within the exterior capture budget.
#include "scene/CaptureBudget.h"
#include "core/PerformanceProfiler.h"

namespace ws
{
namespace
{
// Count the storage occupied by every mip and array slice of a retained texture.
std::uint64_t TextureBytes(ID3D11Resource* resource)
{
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture))))
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC descriptor{};
    texture->GetDesc(&descriptor);
    const bool bc8 =
        (descriptor.Format >= DXGI_FORMAT_BC1_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC1_UNORM_SRGB) ||
        (descriptor.Format >= DXGI_FORMAT_BC4_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC4_SNORM);
    const bool bc16 =
        (descriptor.Format >= DXGI_FORMAT_BC2_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC3_UNORM_SRGB) ||
        (descriptor.Format >= DXGI_FORMAT_BC5_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC5_SNORM) ||
        (descriptor.Format >= DXGI_FORMAT_BC6H_TYPELESS && descriptor.Format <= DXGI_FORMAT_BC7_UNORM_SRGB);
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
        size += bc8 || bc16
                    ? static_cast<std::uint64_t>((mipWidth + 3) / 4) * ((mipHeight + 3) / 4) * (bc8 ? 8 : 16)
                    : static_cast<std::uint64_t>(mipWidth) * mipHeight * bytesPerPixel;
        mipWidth = std::max(1u, mipWidth / 2);
        mipHeight = std::max(1u, mipHeight / 2);
    }
    return size * descriptor.ArraySize * descriptor.SampleDesc.Count;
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

    // Remove allocations tentatively charged to an incomplete skin group.
    void RollBackGroup()
    {
        for (auto* resource : addedResources)
        {
            retained.Get().erase(resource);
        }
        for (auto* track : addedTracks)
        {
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

// Account for the draw's geometry, textures, and animation before retaining it.
bool RetainDraw(const Draw& draw, Budget& budget, Snapshot& snapshot, std::uint64_t limit, bool grouped)
{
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
} // namespace

// Choose which scenery to keep and account for any optional normal maps.
IncrementalTask RetainWithinBudgetIncrementally(Snapshot& snapshot, const Config& settings,
                                               DeferredReleaseQueue* retirement)
{
    std::vector<std::size_t> retained;
    Budget budget(retirement);
    const auto limit = static_cast<std::uint64_t>(settings.maxRetainedMiB) * 1024 * 1024;
    const auto candidates = snapshot.geometry.size();
    retained.reserve(std::min<std::size_t>(candidates, settings.maxDraws));
    std::vector<bool> selected(candidates);
    DeferredContainer<std::unordered_set<RE::FormID>> retainedSupported(retirement), retainedCovered(retirement);
    auto& supported = retainedSupported.Get();
    auto& covered = retainedCovered.Get();
    DeferredContainer<std::unordered_map<unsigned, std::vector<std::size_t>>> retainedSkinGroups(retirement);
    auto& skinGroups = retainedSkinGroups.Get();
    for (std::size_t index = 0; index < candidates; ++index)
    {
        co_await IncrementalTask::Pause{};
        const auto& draw = snapshot.geometry[index];
        if (draw.structure)
        {
            supported.insert(draw.owner);
        }
        if (draw.skinGroup)
        {
            skinGroups[draw.skinGroup].push_back(index);
        }
    }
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
    // Retain candidates in priority order until the current pass reaches its limit.
    const auto retainPass = [&](auto matches, unsigned maxDraws, std::uint64_t maxBytes) -> IncrementalTask
    {
        for (size_t index = 0; index < candidates; ++index)
        {
            co_await IncrementalTask::Pause{};
            if (retained.size() >= maxDraws)
            {
                break;
            }
            auto& draw = snapshot.geometry[index];
            if (selected[index] || !matches(draw))
            {
                continue;
            }
            if (!draw.skinGroup)
            {
                if (RetainDraw(draw, budget, snapshot, maxBytes, false))
                {
                    keep(index);
                }
                continue;
            }
            const auto& group = skinGroups.at(draw.skinGroup);
            if (index != group.front() || group.size() > maxDraws - retained.size())
            {
                continue;
            }
            const auto before = snapshot.retainedBytes;
            const bool fits = std::all_of(
                group.begin(), group.end(), [&](std::size_t part)
                { return RetainDraw(snapshot.geometry[part], budget, snapshot, maxBytes, true); });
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
                budget.RollBackGroup();
                snapshot.retainedBytes = before;
            }
        }
    };
    const auto distant = [](const Draw& draw) { return draw.distant; };
    co_await retainPass([](const Draw& draw) { return draw.distant && draw.water; },
                        std::max(1u, settings.maxDraws / 16), limit / 16);
    co_await retainPass(distant, settings.maxDraws / 4, limit / 4);
    // Keep facade windows and nearby terrain and water ahead of ordinary detail.
    const auto localEssential = [](const Draw& draw)
    { return !draw.distant && (draw.windowCandidate || draw.landscape || draw.water); };
    if (!supported.empty())
    {
        // Share the remaining capacity with buildings before layered terrain can fill it.
        const auto firstDrawLimit = retained.size() + (settings.maxDraws - retained.size()) / 2;
        const auto firstByteLimit = snapshot.retainedBytes + (limit - snapshot.retainedBytes) / 2;
        co_await retainPass(localEssential, static_cast<unsigned>(firstDrawLimit), firstByteLimit);
        // Give each building a broad opaque surface before keeping additional material groups.
        co_await retainPass([&](const Draw& draw) { return draw.structure && !covered.contains(draw.owner); },
                            settings.maxDraws, limit);
    }
    co_await retainPass(localEssential, settings.maxDraws, limit);
    // Small moving features can still be prominent through a window. Give the
    // closest ones a bounded share of the space left after static essentials.
    const auto motionDrawLimit =
        std::min<std::size_t>(settings.maxDraws, retained.size() + settings.maxDraws / 32);
    const auto motionByteLimit = std::min(limit, snapshot.retainedBytes + limit / 32);
    co_await retainPass([](const Draw& draw) { return !draw.distant && draw.motion; },
                        static_cast<unsigned>(motionDrawLimit), motionByteLimit);
    co_await retainPass([](const Draw& draw) { return !draw.distant; }, settings.maxDraws, limit);
    co_await retainPass(distant, settings.maxDraws, limit);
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
    for (bool isDistant : {false, true})
    {
        for (const auto index : retained)
        {
            auto& draw = snapshot.geometry[index];
            co_await IncrementalTask::Pause{};
            if (draw.distant != isDistant || draw.windowCandidate || !draw.normal)
            {
                continue;
            }
            const auto normal = Resource(draw.normal.Get());
            const auto cost = budget.Cost(normal.Get());
            if (snapshot.retainedBytes + cost <= limit)
            {
                snapshot.retainedBytes += cost;
                budget.retained.Get().insert(normal.Get());
                continue;
            }
            draw.normal.Reset();
            draw.normalLease.reset();
            draw.normalOwner.reset();
            ++snapshot.omittedNormalMaps;
        }
    }
    // Compact in place so cancellation never strands GPU owners in a coroutine local.
    std::vector<std::size_t> destination(candidates);
    std::size_t next = 0;
    for (const auto index : retained)
    {
        co_await IncrementalTask::Pause{};
        destination[index] = next++;
    }
    for (std::size_t index = 0; index < candidates; ++index)
    {
        co_await IncrementalTask::Pause{};
        if (!selected[index])
        {
            destination[index] = next++;
        }
    }
    for (std::size_t index = 0; index < candidates; ++index)
    {
        while (destination[index] != index)
        {
            co_await IncrementalTask::Pause{};
            const auto target = destination[index];
            std::swap(snapshot.geometry[index], snapshot.geometry[target]);
            std::swap(destination[index], destination[target]);
        }
    }
    while (snapshot.geometry.size() > retained.size())
    {
        co_await IncrementalTask::Pause{};
        snapshot.geometry.pop_back();
    }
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
