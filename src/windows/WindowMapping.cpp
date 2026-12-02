// Read captured window geometry and map its openings between the two sides of an entrance.
#include "windows/WindowMapping.h"
#include "rendering/DrawBindings.h"
#include "rendering/RetainedTexture.h"
#include "windows/TextureAperture.h"
#include "windows/MappingSnapshot.h"
#include "windows/WindowPlacementRules.h"
#include <sstream>
#include "core/AsyncFileWriter.h"
#include "core/ProcessLifetime.h"

namespace ws
{
namespace
{
// Reuse positioned geometry only while its coverage inputs still match.
bool SameMesh(const Draw& a, const Draw& b)
{
    return a.vertices == b.vertices && a.indices == b.indices && a.owner == b.owner && a.stride == b.stride &&
           a.windowCandidate == b.windowCandidate && a.aperture == b.aperture &&
           a.autoAperture == b.autoAperture && a.hasUV == b.hasUV && a.uvOffset == b.uvOffset &&
           a.clampMode == b.clampMode && std::memcmp(&a.uvTransform, &b.uvTransform, sizeof(Float4)) == 0 &&
           (!a.autoAperture ||
            (a.diffuseSRGB == b.diffuseSRGB && SameTexture2DView(a.diffuse.Get(), b.diffuse.Get()) &&
             SameTexture2DView(a.normal.Get(), b.normal.Get()) &&
             SameTexture2DView(a.apertureEnvironmentMask.Get(), b.apertureEnvironmentMask.Get()) &&
             SameTexture2DView(a.apertureGlow.Get(), b.apertureGlow.Get()) &&
             SameTexture2DView(a.apertureMaterialMask.Get(), b.apertureMaterialMask.Get()))) &&
           std::memcmp(&a.world, &b.world, sizeof(Mat4)) == 0 && a.ranges.size() == b.ranges.size() &&
           std::equal(a.ranges.begin(), a.ranges.end(), b.ranges.begin(),
                      [](auto x, auto y) { return x.first == y.first && x.count == y.count; });
}
// Only retained solid building geometry can supply a facade plane.
bool IsOpaqueFacadeDraw(const Draw& draw)
{
    return draw.structure && draw.fullPrecision && draw.surface.x < 0;
}
// Retain adjacent opaque street walls as local context. Never add their glazing to the building.
bool IsDoorwayWallContext(const Draw& draw, const Frame& frame)
{
    if (!frame.exteriorEntrance || !frame.entranceVolume.valid || !IsOpaqueFacadeDraw(draw))
    {
        return false;
    }
    const auto shell = std::find_if(frame.exterior->shells.begin(), frame.exterior->shells.end(),
                                    [&](const FacadeShell& item) { return item.owner == draw.owner; });
    const float reach = draw.radius + 384.f;
    return shell != frame.exterior->shells.end() && shell->volume.valid &&
           !StraddlesHostElevation(frame.entranceVolume, shell->volume) &&
           Distance2(draw.center, *frame.exteriorEntrance) <= reach * reach;
}
// Limit detail readback to small statics whose bounds can reach an actual opening.
bool IsNearExteriorOpening(const Draw& draw, const WindowSurface& pane)
{
    const auto offset = draw.center - pane.center;
    const Vec3 tangent{-pane.normal.y, pane.normal.x, 0};
    return std::abs(WindowDot(offset, pane.normal)) <= draw.radius + 64 &&
           std::abs(WindowDot(offset, tangent)) <= draw.radius + .5f * pane.width &&
           std::abs(offset.z) <= draw.radius + .5f * pane.height;
}
// Recover a single planar pane when the automatic mask finds no glass.
void AddEstimatedAperture(std::vector<WindowSurface>& surfaces, std::span<const Vec3> positions,
                          std::span<const std::uint16_t> triangles, std::span<const IndexRange> ranges)
{
    if (!surfaces.empty())
    {
        return;
    }
    auto components = SplitWindowSurfaces(positions, triangles, ranges);
    if (components.size() != 1)
    {
        return;
    }
    const auto countIndices = [](size_t total, const IndexRange& range) { return total + range.count; };
    auto& pane = components.front();
    // A small or sloped frame face can disappear during splitting. Require
    // the entire draw to support the pane before rendering an estimated inset.
    if (std::accumulate(pane.ranges.begin(), pane.ranges.end(), size_t{}, countIndices) ==
        std::accumulate(ranges.begin(), ranges.end(), size_t{}, countIndices))
    {
        pane.estimatedAperture = true;
        surfaces.push_back(std::move(pane));
    }
}
// Queue an asynchronous copy into a bounded staging buffer.
bool CopyBuffer(ID3D11Buffer* source, ComPtr<ID3D11Buffer>& target, RenderDevice& gpu)
{
    if (!source)
    {
        return false;
    }
    D3D11_BUFFER_DESC descriptor{};
    source->GetDesc(&descriptor);
    // Bound transient staging memory independently of exterior retention.
    if (!descriptor.ByteWidth || descriptor.ByteWidth > 16 * 1024 * 1024)
    {
        return false;
    }
    descriptor.Usage = D3D11_USAGE_STAGING;
    descriptor.BindFlags = descriptor.MiscFlags = descriptor.StructureByteStride = 0;
    descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(gpu.device->CreateBuffer(&descriptor, nullptr, &target)))
    {
        return false;
    }
    gpu.context->CopyResource(target.Get(), source);
    return true;
}
// Reserve both buffers and a worst-case mask before adding a mesh to the staging batch.
std::uint64_t StagingBytes(const Draw& draw, bool facadeOnly)
{
    std::uint64_t bytes = !facadeOnly && draw.autoAperture ? 1024 * 1024 : 0;
    for (auto* buffer : {draw.vertices.Get(), draw.indices.Get()})
    {
        if (buffer)
        {
            D3D11_BUFFER_DESC descriptor{};
            buffer->GetDesc(&descriptor);
            if (descriptor.ByteWidth > 16 * 1024 * 1024)
            {
                // Let Start reject unsupported buffers instead of waiting for staging capacity.
                return 0;
            }
            bytes += descriptor.ByteWidth;
        }
    }
    return bytes;
}
} // namespace
// Match all detector inputs, including the loaded texture's exposed mip.
bool WindowMapping::MaterialReadback::Matches(const Draw& draw) const
{
    return srgb == draw.diffuseSRGB && SameTexture2DView(diffuse.Get(), draw.diffuse.Get()) &&
           SameTexture2DView(normal.Get(), draw.normal.Get()) &&
           SameTexture2DView(environmentMask.Get(), draw.apertureEnvironmentMask.Get()) &&
           SameTexture2DView(glow.Get(), draw.apertureGlow.Get()) &&
           SameTexture2DView(materialMask.Get(), draw.apertureMaterialMask.Get());
}

// Drop staged and matched geometry when the captured scene changes.
void WindowMapping::Reset()
{
    pending.clear();
    materialReadbacks.clear();
    meshes.clear();
    windows.clear();
    interior.clear();
    exterior.clear();
    facades.clear();
    facadeDetails.clear();
    snapshot.reset();
    cell = host = 0;
    dirty = false;
    mappingDirty = true;
    placements.clear();
    matchReport = {};
    facadeVolume = {};
    entrance.reset();
    mappingDigest.reset();
    diagnosticWrite = {};
    diagnosticsDirty = true;
    diagnosticSnapshotCount = 0;
    loggedCounts = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
}
// Queue staging copies and reuse the exact mask that the draw passes will bind.
bool WindowMapping::Start(size_t index, RenderDevice& gpu, const DrawBindings& bindings,
                          bool& canGenerateAperture, bool facadeOnly, std::uint64_t stagingBytes)
{
    Readback job;
    job.mesh = index;
    job.facadeOnly = facadeOnly;
    job.stagingBytes = stagingBytes;
    const auto& draw = meshes[index].draw;
    const bool isInterior = std::find(interior.begin(), interior.end(), index) != interior.end();
    bool valid = facadeOnly || draw.autoAperture || draw.aperture < settings.apertures.size();
    const auto cached = std::find_if(materialReadbacks.begin(), materialReadbacks.end(),
                                     [&](const auto& item) { return item.Matches(draw); });
    if (!facadeOnly && draw.autoAperture && draw.hasUV && cached != materialReadbacks.end())
    {
        job.mask = cached->mask;
        valid = static_cast<bool>(job.mask);
    }
    else if (!facadeOnly && draw.autoAperture && draw.hasUV)
    {
        ComPtr<ID3D11ShaderResourceView> mask;
        if (const auto prepared = bindings.FindAutomaticAperture(draw))
        {
            mask = *prepared;
        }
        else
        {
            // The interior pass owns its masks. Exterior-only materials can
            // spend this frame's budget once the interior generation is idle.
            if (!canGenerateAperture || isInterior)
            {
                return false;
            }
            canGenerateAperture = false;
            MakeTextureAperture(gpu.device.Get(), gpu.context.Get(), gpu.apertureCS.Get(), draw.diffuse.Get(),
                                draw.normal.Get(), draw.diffuseSRGB, &mask, gpu.apertureAtlasCS.Get(),
                                draw.apertureEnvironmentMask.Get(), draw.apertureGlow.Get(),
                                draw.apertureMaterialMask.Get());
        }
        valid = static_cast<bool>(mask);
        if (valid)
        {
            ComPtr<ID3D11Resource> source;
            mask->GetResource(&source);
            ComPtr<ID3D11Texture2D> texture;
            valid = SUCCEEDED(source.As(&texture));
            if (valid)
            {
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                desc.Usage = D3D11_USAGE_STAGING;
                desc.BindFlags = desc.MiscFlags = 0;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                valid = SUCCEEDED(gpu.device->CreateTexture2D(&desc, nullptr, &job.mask));
                if (valid)
                {
                    gpu.context->CopyResource(job.mask.Get(), texture.Get());
                }
            }
        }
        // Mapping reads the same atlas for many independent window meshes.
        // Keep at most 16 one-MiB masks, including cached generation failures.
        if (materialReadbacks.size() == 16)
        {
            materialReadbacks.erase(materialReadbacks.begin());
        }
        materialReadbacks.push_back({draw.diffuse, draw.normal, draw.apertureEnvironmentMask,
                                     draw.apertureGlow, draw.apertureMaterialMask, job.mask,
                                     draw.diffuseSRGB});
    }
    if ((!valid && !(isInterior && draw.autoAperture)) ||
        !CopyBuffer(draw.vertices.Get(), job.vertices, gpu) ||
        !CopyBuffer(draw.indices.Get(), job.indices, gpu))
    {
        meshes[index].ready = true;
        return false;
    }
    pending.push_back(std::move(job));
    return true;
}
// Poll staging without waiting for the GPU, then extract window surfaces or opaque wall triangles.
bool WindowMapping::Finish(Readback& job, RenderDevice& gpu)
{
    D3D11_MAPPED_SUBRESOURCE vertices{}, indices{}, mask{};
    const auto vr =
        gpu.context->Map(job.vertices.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &vertices);
    if (vr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        return false;
    }
    const auto ir = SUCCEEDED(vr) ? gpu.context->Map(job.indices.Get(), 0, D3D11_MAP_READ,
                                                     D3D11_MAP_FLAG_DO_NOT_WAIT, &indices)
                                  : E_FAIL;
    if (ir == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        gpu.context->Unmap(job.vertices.Get(), 0);
        return false;
    }
    const auto mr = job.mask && SUCCEEDED(ir) ? gpu.context->Map(job.mask.Get(), 0, D3D11_MAP_READ,
                                                                 D3D11_MAP_FLAG_DO_NOT_WAIT, &mask)
                                              : S_OK;
    if (mr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        gpu.context->Unmap(job.vertices.Get(), 0);
        gpu.context->Unmap(job.indices.Get(), 0);
        return false;
    }
    auto& mesh = meshes[job.mesh];
    if (SUCCEEDED(vr) && SUCCEEDED(ir))
    {
        D3D11_BUFFER_DESC vd{}, id{};
        job.vertices->GetDesc(&vd);
        job.indices->GetDesc(&id);
        if (mesh.draw.fullPrecision && mesh.draw.stride >= 12)
        {
            std::vector<Vec3> positions(std::min(vd.ByteWidth / mesh.draw.stride, 65536u));
            for (size_t i = 0; i < positions.size(); ++i)
            {
                Vec3 local;
                std::memcpy(&local, static_cast<const char*>(vertices.pData) + i * mesh.draw.stride,
                            sizeof(local));
                positions[i] = Transform(mesh.draw.world, local);
            }
            const std::span<const std::uint16_t> triangles{static_cast<const std::uint16_t*>(indices.pData),
                                                           std::min(mesh.draw.count, id.ByteWidth / 2)};
            if (job.facadeOnly)
            {
                mesh.walls = ReadFacadeTriangles(positions, triangles, mesh.draw.ranges);
            }
            const auto* profile = !mesh.draw.autoAperture && mesh.draw.aperture < settings.apertures.size()
                                      ? &settings.apertures[mesh.draw.aperture]
                                      : nullptr;
            std::vector<std::uint8_t> glass;
            if (!job.facadeOnly && (mask.pData || profile) && mesh.draw.hasUV &&
                mesh.draw.uvOffset + 4 <= mesh.draw.stride)
            {
                std::vector<UVPoint> uv(positions.size());
                for (size_t i = 0; i < uv.size(); ++i)
                {
                    std::uint16_t half[2];
                    std::memcpy(half,
                                static_cast<const char*>(vertices.pData) + i * mesh.draw.stride +
                                    mesh.draw.uvOffset,
                                4);
                    const auto transform = mesh.draw.uvTransform;
                    uv[i] = {WindowUVHalf(half[0]) * transform.x + transform.z,
                             WindowUVHalf(half[1]) * transform.y + transform.w};
                }
                D3D11_TEXTURE2D_DESC md{};
                if (job.mask)
                {
                    job.mask->GetDesc(&md);
                }
                glass = WindowGlassTriangles(
                    uv, triangles,
                    [&](float s, float t)
                    {
                        s = mesh.draw.clampMode & 2 ? s - std::floor(s) : std::clamp(s, 0.f, 1.f);
                        t = mesh.draw.clampMode & 1 ? t - std::floor(t) : std::clamp(t, 0.f, 1.f);
                        if (!job.mask)
                        {
                            return profile && profile->Contains(s, t);
                        }
                        const auto x = std::min(md.Width - 1, unsigned(s * md.Width));
                        const auto y = std::min(md.Height - 1, unsigned(t * md.Height));
                        return static_cast<const std::uint8_t*>(mask.pData)[y * mask.RowPitch + x] >= 128;
                    });
            }
            if (!job.facadeOnly && (!glass.empty() || (profile && profile->glassOnly)))
            {
                mesh.surfaces = SplitWindowSurfaces(positions, triangles, mesh.draw.ranges, glass);
                if (std::find(exterior.begin(), exterior.end(), job.mesh) != exterior.end())
                {
                    if (IsOpaqueFacadeDraw(mesh.draw) && !glass.empty() && (job.mask || profile) &&
                        !(profile && profile->glassOnly))
                    {
                        mesh.walls = ReadFacadeTriangles(positions, triangles, mesh.draw.ranges, glass);
                    }
                    auto frames = SplitWindowSurfaces(positions, triangles, mesh.draw.ranges, {}, true);
                    for (auto& pane : mesh.surfaces)
                    {
                        pane.frontDepth = WindowFrontDepth(pane, frames);
                    }
                    for (auto circle : CircularWindowFacades(frames))
                    {
                        FramedWindowCircle framed;
                        for (const auto i : circle.openings)
                        {
                            framed.surfaces.push_back(frames[i]);
                            framed.surfaces.back().ranges.clear();
                        }
                        circle.openings.resize(framed.surfaces.size());
                        std::iota(circle.openings.begin(), circle.openings.end(), 0);
                        framed.circle = std::move(circle);
                        mesh.framedCircles.push_back(std::move(framed));
                    }
                }
            }
            if (!job.facadeOnly && mesh.draw.autoAperture &&
                std::find(interior.begin(), interior.end(), job.mesh) != interior.end())
            {
                AddEstimatedAperture(mesh.surfaces, positions, triangles, mesh.draw.ranges);
            }
        }
    }
    if (SUCCEEDED(vr))
    {
        gpu.context->Unmap(job.vertices.Get(), 0);
    }
    if (SUCCEEDED(ir))
    {
        gpu.context->Unmap(job.indices.Get(), 0);
    }
    if (mask.pData)
    {
        gpu.context->Unmap(job.mask.Get(), 0);
    }
    mesh.ready = true;
    dirty = mappingDirty = true;
    return true;
}
// Refresh active mesh captures and publish placements after all copies complete.
const std::vector<MappedWindow>& WindowMapping::Update(const Frame& frame, RenderDevice& gpu,
                                                       DrawBindings& bindings)
{
    bool canGenerateAperture = !bindings.PrepareApertures(frame.panes);
    if (snapshot.lock() != frame.exterior || cell != frame.cell || host != frame.host)
    {
        Reset();
        snapshot = frame.exterior;
        cell = frame.cell;
        host = frame.host;
    }
    if (diagnosticWrite.valid() &&
        diagnosticWrite.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        if (diagnosticWrite.get())
        {
            mappingDigest = pendingMappingDigest;
        }
        else
        {
            spdlog::warn("Could not write window mapping snapshot for {:08X}", cell);
            dirty = diagnosticsDirty = true;
        }
    }
    // Bound CPU analysis as well as staging memory; one large mesh may exceed this slice.
    const auto analysisDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
    std::erase_if(pending, [&](Readback& job)
                  { return std::chrono::steady_clock::now() < analysisDeadline && Finish(job, gpu); });
    const auto obtain = [&](const Draw& draw)
    {
        const auto found = std::find_if(meshes.begin(), meshes.end(),
                                        [&](const auto& item) { return SameMesh(item.draw, draw); });
        if (found != meshes.end())
        {
            // Texture streaming can replace independent SRVs. Reuse
            // the numeric geometry analysis while binding the current views.
            if (found->draw.diffuse != draw.diffuse || found->draw.normal != draw.normal)
            {
                found->draw = draw;
                dirty = true;
            }
            return static_cast<size_t>(found - meshes.begin());
        }
        meshes.push_back({draw});
        dirty = mappingDirty = true;
        return meshes.size() - 1;
    };
    std::vector<size_t> nextInterior, nextExterior, nextFacades;
    for (const auto& draw : frame.panes)
    {
        nextInterior.push_back(obtain(draw));
    }
    if (frame.host)
    {
        for (const auto& draw : frame.exterior->geometry)
        {
            const auto owner = std::find(frame.hostOwners.begin(), frame.hostOwners.end(), draw.owner);
            if (draw.owner != frame.host && owner == frame.hostOwners.end())
            {
                if (IsDoorwayWallContext(draw, frame))
                {
                    nextFacades.push_back(obtain(draw));
                }
                continue;
            }
            if (draw.windowCandidate)
            {
                nextExterior.push_back(obtain(draw));
            }
            else if (IsOpaqueFacadeDraw(draw))
            {
                nextFacades.push_back(obtain(draw));
            }
        }
    }
    std::vector<size_t> nextDetails;
    if (!nextExterior.empty() && std::all_of(nextExterior.begin(), nextExterior.end(),
                                             [&](size_t index) { return meshes[index].ready; }))
    {
        for (const auto& draw : frame.exterior->geometry)
        {
            if (!draw.facadeDetail || draw.radius > 256 || !draw.fullPrecision || draw.owner == frame.host ||
                std::find(frame.hostOwners.begin(), frame.hostOwners.end(), draw.owner) !=
                    frame.hostOwners.end())
            {
                continue;
            }
            const bool nearOpening =
                std::any_of(nextExterior.begin(), nextExterior.end(),
                            [&](size_t index)
                            {
                                const auto& surfaces = meshes[index].surfaces;
                                return std::any_of(surfaces.begin(), surfaces.end(), [&](const auto& pane)
                                                   { return IsNearExteriorOpening(draw, pane); });
                            });
            if (nearOpening)
            {
                nextDetails.push_back(obtain(draw));
            }
        }
    }
    if (nextInterior != interior || nextExterior != exterior || nextFacades != facades ||
        nextDetails != facadeDetails || std::memcmp(&doorPortal, &frame.portal, sizeof(Mat4)) ||
        facadeVolume.valid != frame.hostVolume.valid ||
        std::memcmp(&facadeVolume.worldToBox, &frame.hostVolume.worldToBox, sizeof(Mat4)) ||
        entrance.has_value() != frame.exteriorEntrance.has_value() ||
        (entrance && frame.exteriorEntrance && Distance2(*entrance, *frame.exteriorEntrance) > 1))
    {
        interior = std::move(nextInterior);
        exterior = std::move(nextExterior);
        facades = std::move(nextFacades);
        facadeDetails = std::move(nextDetails);
        doorPortal = frame.portal;
        facadeVolume = frame.hostVolume;
        entrance = frame.exteriorEntrance;
        dirty = mappingDirty = true;
        windows.clear();
    }
    if (pending.empty())
    {
        std::vector<bool> used(meshes.size());
        for (const auto* list : {&interior, &exterior, &facades, &facadeDetails})
        {
            for (auto index : *list)
            {
                used[index] = true;
            }
        }
        if (std::find(used.begin(), used.end(), false) != used.end())
        {
            std::vector<Mesh> retained;
            std::vector<size_t> remap(meshes.size());
            for (size_t i = 0; i < meshes.size(); ++i)
            {
                if (used[i])
                {
                    remap[i] = retained.size();
                    retained.push_back(std::move(meshes[i]));
                }
            }
            for (auto* list : {&interior, &exterior, &facades, &facadeDetails})
            {
                for (auto& index : *list)
                {
                    index = remap[index];
                }
            }
            meshes = std::move(retained);
            windows.clear();
            dirty = mappingDirty = true;
        }
    }
    // Do not publish partial assignments: adding a later window must not steal
    // an already visible correspondence during initial readback.
    constexpr size_t maxReadbacks = 32;
    constexpr std::uint64_t maxStagingBytes = 64 * 1024 * 1024;
    const auto submissionDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
    auto stagingBytes =
        std::accumulate(pending.begin(), pending.end(), std::uint64_t{},
                        [](std::uint64_t total, const Readback& job) { return total + job.stagingBytes; });
    bool waiting = false;
    for (const auto* list : {&exterior, &interior, &facades, &facadeDetails})
    {
        for (const auto index : *list)
        {
            if (!meshes[index].ready)
            {
                const bool queued = std::any_of(pending.begin(), pending.end(),
                                                [&](const Readback& job) { return job.mesh == index; });
                const bool facadeOnly = list == &facades || list == &facadeDetails;
                const auto bytes = StagingBytes(meshes[index].draw, facadeOnly);
                if (!queued && pending.size() < maxReadbacks && bytes <= maxStagingBytes - stagingBytes &&
                    std::chrono::steady_clock::now() < submissionDeadline)
                {
                    if (Start(index, gpu, bindings, canGenerateAperture, facadeOnly, bytes))
                    {
                        stagingBytes += bytes;
                    }
                }
                waiting |= !meshes[index].ready;
            }
        }
    }
    if (waiting)
    {
        return windows;
    }
    if (!dirty)
    {
        return windows;
    }
    dirty = false;
    windows.clear();
    std::vector<WindowSurface> inside, outside;
    std::vector<FramedWindowCircle> framedCircles;
    std::vector<size_t> owners;
    std::vector<MappingSource> insideSources, outsideSources;
    const auto sourceOf = [](const Draw& draw)
    { return MappingSource{draw.owner, draw.model, draw.shape, draw.texture}; };
    for (const auto index : interior)
    {
        for (const auto& surface : meshes[index].surfaces)
        {
            if (!frame.interiorHeight.Contains(surface.center.z))
            {
                continue;
            }
            inside.push_back(surface);
            owners.push_back(index);
            insideSources.push_back(sourceOf(meshes[index].draw));
        }
    }
    for (const auto index : exterior)
    {
        framedCircles.insert(framedCircles.end(), meshes[index].framedCircles.begin(),
                             meshes[index].framedCircles.end());
        for (const auto& surface : meshes[index].surfaces)
        {
            outside.push_back(surface);
            outsideSources.push_back(sourceOf(meshes[index].draw));
        }
    }
    // Independent SRVs are refreshed periodically even when geometry is identical.
    // Rebind those resources without running the correspondence solver again.
    if (mappingDirty)
    {
        matchReport = {};
        std::vector<std::span<const FacadeTriangle>> walls, glazingWalls, entranceWalls, doorwayWalls,
            details;
        // If a view misses the wall entirely, prefer pieces that actually carry
        // the building's glazing. Connected shells can include nearby city walls.
        for (const auto* list : {&facades, &exterior})
        {
            for (const auto index : *list)
            {
                if (!meshes[index].walls.empty())
                {
                    const auto& mesh = meshes[index];
                    const auto owner = mesh.draw.owner;
                    if (owner == frame.host || IsDoorwayWallContext(mesh.draw, frame))
                    {
                        doorwayWalls.emplace_back(mesh.walls);
                    }
                    if (owner != frame.host && std::find(frame.hostOwners.begin(), frame.hostOwners.end(),
                                                         owner) == frame.hostOwners.end())
                    {
                        continue;
                    }
                    walls.emplace_back(mesh.walls);
                    if (std::any_of(outsideSources.begin(), outsideSources.end(),
                                    [&](const MappingSource& source)
                                    { return source.owner == mesh.draw.owner; }))
                    {
                        glazingWalls.emplace_back(mesh.walls);
                    }
                    if (mesh.draw.owner == frame.host)
                    {
                        entranceWalls.emplace_back(mesh.walls);
                    }
                }
            }
        }
        for (const auto index : facadeDetails)
        {
            if (!meshes[index].walls.empty())
            {
                details.emplace_back(meshes[index].walls);
            }
        }
        const WindowPlacementInput input{
            doorPortal,     frame.hostVolume, frame.exteriorEntrance, inside,    outside, insideSources,
            outsideSources, framedCircles,    frame.entranceVolume,   frame.host};
        placements = PlaceWindows(input, matchReport, walls,
                                  glazingWalls.empty() ? entranceWalls : glazingWalls, details, doorwayWalls);
        mappingDirty = false;
        diagnosticsDirty = true;
    }
    const auto& report = matchReport;
    if (diagnosticsDirty && settings.mappingDiagnostics && !settings.mappingLogDirectory.empty())
    {
        ++diagnosticSnapshotCount;
        std::vector<MappingShell> shells;
        std::vector<MappingEntrance> entrances;
        for (const auto& shell : frame.exterior->shells)
        {
            shells.push_back({shell.owner, shell.volume, shell.center, shell.radius});
        }
        for (const auto* list : {&frame.exterior->buildingEntrances, &frame.exterior->doors})
        {
            for (const auto& door : *list)
            {
                if (std::none_of(entrances.begin(), entrances.end(),
                                 [&](const MappingEntrance& e) { return e.exterior == door.exterior; }))
                {
                    entrances.push_back({door.exterior, door.host, door.cell, door.outside, door.outsideYaw});
                }
            }
        }
        std::ostringstream data;
        WriteMappingSnapshot(data, cell, host, doorPortal, frame.hostVolume, frame.exteriorEntrance, inside,
                             outside, insideSources, outsideSources, placements, report, frame.hostOwners,
                             shells, entrances);
        auto content = data.str();
        const auto digest = std::hash<std::string>{}(content);
        diagnosticsDirty = false;
        if (mappingDigest != digest || diagnosticWrite.valid())
        {
            const auto path =
                settings.mappingLogDirectory / fmt::format("Windowsill-mapping-{:08X}.json", cell);
            pendingMappingDigest = digest;
            diagnosticWrite = ProcessLifetime<AsyncFileWriter>().Submit(path, std::move(content));
            spdlog::info(
                "Queued window mapping snapshot: {} ({} interior levels/{} rows, {} exterior levels/{} rows)",
                path.string(), report.interiorLevels.size(), report.interiorRows.size(),
                report.exteriorLevels.size(), report.exteriorRows.size());
        }
    }
    size_t paired = 0, estimated = 0, unsupportedFacades = 0;
    for (size_t i = 0; i < placements.size(); ++i)
    {
        if (!placements[i].valid)
        {
            continue;
        }
        auto pane = meshes[owners[i]].draw;
        pane.center = inside[i].center;
        pane.radius = inside[i].radius;
        pane.ranges = inside[i].ranges;
        if (inside[i].estimatedAperture)
        {
            pane.autoAperture = false;
            pane.aperture = UINT_MAX;
        }
        const bool inherited = !placements[i].matched;
        const auto portal = FacadeWindowPortal(placements[i]);
        windows.push_back({std::move(pane), portal, inherited, placements[i].estimated});
        windows.back().roomNormal = WindowUnit(inside[i].normal);
        if (inside[i].estimatedAperture)
        {
            // Inset each edge by one eighth of the surface's size to retain the border.
            const auto center = inside[i].center;
            const auto normal = windows.back().roomNormal;
            windows.back().apertureCenter = {center.x, center.y, center.z, .375f * inside[i].height};
            windows.back().apertureRight = {-normal.y, normal.x, 0, .375f * inside[i].width};
        }
        const auto exteriorIndex = static_cast<size_t>(placements[i].exterior);
        const float frameDepth =
            placements[i].matched && exteriorIndex < outside.size() ? outside[exteriorIndex].frontDepth : 0.f;
        windows.back().exteriorClearance =
            ExteriorGlazingClearance(placements[i], portal, windows.back().roomNormal, frameDepth);
        paired += placements[i].matched;
        estimated += placements[i].estimated;
        unsupportedFacades += !placements[i].facadeSupported;
        if (settings.diagnostics)
        {
            Mat4 inverse{};
            if (Inverse(portal, inverse))
            {
                const auto target = Transform(inverse, inside[i].center);
                const float scale = std::sqrt(Distance2(TransformDirection(portal, {1, 0, 0}), {}));
                spdlog::info(
                    "Window placement {}: paired={}, exterior={}, inside=({:.1f},{:.1f},{:.1f}), "
                    "outside=({:.1f},{:.1f},{:.1f}), scale={:.3f}, clearance={:.2f}, model={}, shape={}",
                    i, placements[i].matched, placements[i].exterior, inside[i].center.x, inside[i].center.y,
                    inside[i].center.z, target.x, target.y, target.z, scale, windows.back().exteriorClearance,
                    windows.back().pane.model, windows.back().pane.shape);
            }
        }
    }
    const std::array counts{
        paired, estimated, inside.size(), outside.size(), frame.hostOwners.size(), unsupportedFacades};
    if (counts != loggedCounts || settings.diagnostics)
    {
        spdlog::info("Window alignment {:08X}: {} paired, {} facade estimates of {} interior surfaces; "
                     "{} exterior surfaces on {} connected shells (entrance shell {:08X}); {} views without "
                     "facade support",
                     cell, paired, estimated, inside.size(), outside.size(),
                     std::max(size_t{1}, frame.hostOwners.size()), host, unsupportedFacades);
    }
    loggedCounts = counts;
    return windows;
}
} // namespace ws
