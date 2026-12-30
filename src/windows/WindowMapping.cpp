// Read captured window geometry and map its openings between the two sides of an entrance.
#include "windows/WindowMapping.h"
#include "rendering/DrawBindings.h"
#include "rendering/RetainedTexture.h"
#include "windows/LeadedWindow.h"
#include "windows/MappingSnapshot.h"
#include "windows/WindowPlacementGeometry.h"
#include "windows/WindowPlacementRules.h"
#include <sstream>
#include "core/AsyncFileWriter.h"
#include "core/LatestTaskWorker.h"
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

// Keep facade triangles alive for the worker without copying them on the render thread.
struct RetainedFacadeMeshes
{
    std::vector<std::shared_ptr<const std::vector<FacadeTriangle>>> owners;
    std::vector<std::span<const FacadeTriangle>> views;

    // Append an immutable mesh and its view in the solver's input order.
    void Add(const std::shared_ptr<const std::vector<FacadeTriangle>>& mesh)
    {
        owners.push_back(mesh);
        views.emplace_back(*mesh);
    }
};

// Detect changes to the oriented volumes used for facade selection and placement.
bool SameVolume(const HostVolume& first, const HostVolume& second)
{
    return first.valid == second.valid &&
           std::memcmp(&first.worldToBox, &second.worldToBox, sizeof(Mat4)) == 0;
}

// Share one exterior pass among coplanar pieces with the same mesh and portal.
std::vector<const WindowOpening*> SharedWindowDraws(std::span<const WindowOpening> openings,
                                                    std::span<const WindowSurface> panes,
                                                    std::span<const size_t> owners,
                                                    std::span<const WindowPlacement> placements)
{
    std::vector<const WindowOpening*> groups(panes.size());
    for (const auto& opening : openings)
    {
        const auto first = opening.pieces.front();
        if (opening.pieces.size() < 2 || !placements[first].valid || panes[first].estimatedAperture)
        {
            continue;
        }
        const auto firstPortal = FacadeWindowPortal(placements[first]);
        const auto& pane = panes[first];
        if (std::ranges::all_of(opening.pieces, [&](size_t piece)
        {
            const auto& member = panes[piece];
            const auto portal = FacadeWindowPortal(placements[piece]);
            return owners[piece] == owners[first] && placements[piece].valid && !member.estimatedAperture &&
                   placements[piece].exterior == placements[first].exterior &&
                   placements[piece].facadeClearance == placements[first].facadeClearance &&
                   Distance2(member.normal, pane.normal) <= 1e-8f &&
                   std::abs(WindowDot(member.center - pane.center, pane.normal)) <= .01f &&
                   std::memcmp(&firstPortal, &portal, sizeof(Mat4)) == 0;
        }))
        {
            for (const auto piece : opening.pieces)
            {
                groups[piece] = &opening;
            }
        }
    }
    return groups;
}

// Accumulate the retained index ranges and depth of one opening's mesh pieces.
WindowSurface CombineWindowDraw(const WindowOpening& opening, std::span<const WindowSurface> panes)
{
    auto combined = opening.surface;
    combined.ranges.clear();
    combined.frontDepth = 0;
    for (const auto piece : opening.pieces)
    {
        const auto& member = panes[piece];
        combined.ranges.insert(combined.ranges.end(), member.ranges.begin(), member.ranges.end());
        const float setback = std::abs(WindowDot(member.center - combined.center, combined.normal));
        combined.frontDepth = std::max(combined.frontDepth, member.frontDepth + setback);
    }
    std::ranges::sort(combined.ranges, {}, &IndexRange::first);
    combined.radius = std::hypot(.5f * combined.width, .5f * combined.height, combined.frontDepth);
    return combined;
}
} // namespace

// Keep the runtime worker alive for the Skyrim process.
WindowMapping::WindowMapping(const Config& settings)
    : WindowMapping(settings, ProcessLifetime<LatestTaskWorker>())
{
}

// Bind a worker that processes numeric placement inputs off the render thread.
WindowMapping::WindowMapping(const Config& settings, LatestTaskWorker& worker)
    : settings(settings), worker(worker)
{
}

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
    InvalidatePlacement();
    windows.clear();
    pending.clear();
    materialReadbacks.clear();
    meshes.clear();
    interior.clear();
    exterior.clear();
    facades.clear();
    facadeDetails.clear();
    snapshot.reset();
    cell = host = 0;
    dirty = false;
    placement = {};
    facadeVolume = {};
    entrance.reset();
    entranceVolume = {};
    placementHeight = {};
    placementHostOwners.clear();
    diagnosticWrite = {};
    diagnosticsDirty = true;
    diagnosticSnapshotCount = 0;
    loggedCounts = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
}
// Discard the old result without blocking on its worker.
void WindowMapping::InvalidatePlacement()
{
    placementWork = {};
    dirty = mappingDirty = true;
}
// Queue staging copies and reuse the exact mask that the draw passes will bind.
bool WindowMapping::Start(size_t index, RenderDevice& gpu, DrawBindings& bindings,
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
        if (const auto prepared = bindings.FindAutomaticAperture(draw, !isInterior))
        {
            mask = *prepared;
        }
        else
        {
            // The interior pass owns its masks. Exterior-only materials can
            // spend this frame's budget once the interior generation is idle.
            if (canGenerateAperture && !isInterior)
            {
                canGenerateAperture = false;
                bindings.RequestExteriorAperture(draw);
            }
            return false;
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
        gpu.immediate->Map(job.vertices.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &vertices);
    if (vr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        return false;
    }
    const auto ir = SUCCEEDED(vr) ? gpu.immediate->Map(job.indices.Get(), 0, D3D11_MAP_READ,
                                                     D3D11_MAP_FLAG_DO_NOT_WAIT, &indices)
                                  : E_FAIL;
    if (ir == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        gpu.immediate->Unmap(job.vertices.Get(), 0);
        return false;
    }
    const auto mr = job.mask && SUCCEEDED(ir) ? gpu.immediate->Map(job.mask.Get(), 0, D3D11_MAP_READ,
                                                                 D3D11_MAP_FLAG_DO_NOT_WAIT, &mask)
                                              : S_OK;
    if (mr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        gpu.immediate->Unmap(job.vertices.Get(), 0);
        gpu.immediate->Unmap(job.indices.Get(), 0);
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
                mesh.walls = std::make_shared<const std::vector<FacadeTriangle>>(
                    ReadFacadeTriangles(positions, triangles, mesh.draw.ranges));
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
                        mesh.walls = std::make_shared<const std::vector<FacadeTriangle>>(
                            ReadFacadeTriangles(positions, triangles, mesh.draw.ranges, glass));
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
                else if (std::ranges::contains(interior, job.mesh))
                {
                    CombineLeadedWindowLights(mesh.surfaces);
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
        gpu.immediate->Unmap(job.vertices.Get(), 0);
    }
    if (SUCCEEDED(ir))
    {
        gpu.immediate->Unmap(job.indices.Get(), 0);
    }
    if (mask.pData)
    {
        gpu.immediate->Unmap(job.mask.Get(), 0);
    }
    mesh.ready = true;
    mesh.firstRevealId = nextRevealId;
    nextRevealId += mesh.surfaces.size();
    InvalidatePlacement();
    return true;
}

// Gather only numeric surfaces and material identities for the active room and exterior facade.
WindowMapping::PlacementSurfaces WindowMapping::GatherPlacementSurfaces(const Frame& frame) const
{
    PlacementSurfaces surfaces;
    // Preserve the mesh identity used for alignment diagnostics and overlay detection.
    const auto sourceOf = [](const Draw& draw)
    { return MappingSource{draw.owner, draw.model, draw.shape, draw.texture, draw.glazingHost != 0}; };
    for (const auto index : interior)
    {
        const auto& mesh = meshes[index];
        for (size_t surfaceIndex = 0; surfaceIndex < mesh.surfaces.size(); ++surfaceIndex)
        {
            const auto& surface = mesh.surfaces[surfaceIndex];
            if (frame.interiorHeight.Contains(surface.center.z))
            {
                surfaces.inside.push_back(surface);
                surfaces.owners.push_back(index);
                surfaces.revealIds.push_back(mesh.firstRevealId + surfaceIndex);
                surfaces.insideSources.push_back(sourceOf(mesh.draw));
            }
        }
    }
    for (const auto index : exterior)
    {
        surfaces.framedCircles.insert(surfaces.framedCircles.end(), meshes[index].framedCircles.begin(),
                                      meshes[index].framedCircles.end());
        for (const auto& surface : meshes[index].surfaces)
        {
            surfaces.outside.push_back(surface);
            surfaces.outsideSources.push_back(sourceOf(meshes[index].draw));
        }
    }
    return surfaces;
}

// Submit a complete, self-contained placement request after all readbacks finish.
void WindowMapping::StartPlacement(const Frame& frame, PlacementSurfaces surfaces)
{
    RetainedFacadeMeshes walls, glazingWalls, entranceWalls, doorwayWalls, details;
    std::vector<std::string> surroundingModels;
    for (const auto& draw : frame.exterior->PlacementGeometry())
    {
        if (draw.windowCandidate && !draw.model.empty() && draw.owner != frame.host &&
            !std::ranges::contains(frame.hostOwners, draw.owner) &&
            (!draw.glazingHost || (draw.glazingHost != frame.host &&
                                  !std::ranges::contains(frame.hostOwners, draw.glazingHost))))
        {
            surroundingModels.push_back(draw.model);
        }
    }
    std::ranges::sort(surroundingModels);
    surroundingModels.erase(std::ranges::unique(surroundingModels).begin(), surroundingModels.end());
    // Prefer wall sections that carry the building's glazing when a view misses the wall.
    for (const auto* list : {&facades, &exterior})
    {
        for (const auto index : *list)
        {
            const auto& mesh = meshes[index];
            if (!mesh.walls || mesh.walls->empty())
            {
                continue;
            }
            const auto owner = mesh.draw.owner;
            if (owner == frame.host || IsDoorwayWallContext(mesh.draw, frame))
            {
                doorwayWalls.Add(mesh.walls);
            }
            if (owner != frame.host &&
                std::find(frame.hostOwners.begin(), frame.hostOwners.end(), owner) == frame.hostOwners.end())
            {
                continue;
            }
            walls.Add(mesh.walls);
            if (std::any_of(surfaces.outsideSources.begin(), surfaces.outsideSources.end(),
                            [owner](const MappingSource& source) { return source.owner == owner; }))
            {
                glazingWalls.Add(mesh.walls);
            }
            if (owner == frame.host)
            {
                entranceWalls.Add(mesh.walls);
            }
        }
    }
    for (const auto index : facadeDetails)
    {
        if (meshes[index].walls && !meshes[index].walls->empty())
        {
            details.Add(meshes[index].walls);
        }
    }
    // Capture no frame, Draw, or D3D object. The solver can finish safely after a room change.
    placementWork = worker.Submit(
        [surfaces = std::move(surfaces), walls = std::move(walls),
         preferredWalls = glazingWalls.views.empty() ? std::move(entranceWalls) : std::move(glazingWalls),
         details = std::move(details), doorwayWalls = std::move(doorwayWalls), portal = doorPortal,
         volume = frame.hostVolume, entry = frame.exteriorEntrance, doorway = frame.entranceVolume,
         host = frame.host, surroundingModels = std::move(surroundingModels)]() mutable
        {
            const WindowPlacementInput input{portal, volume, entry, surfaces.inside, surfaces.outside,
                                             surfaces.insideSources, surfaces.outsideSources,
                                             surfaces.framedCircles, doorway, host, surroundingModels};
            PlacementResult result;
            result.placements =
                PlaceWindows(input, result.report, walls.views, preferredWalls.views, details.views,
                             doorwayWalls.views);
            result.surfaces = std::move(surfaces);
            return result;
        });
}
// Snapshot plain geometry and report data for formatting and disk writes on the diagnostic worker.
void WindowMapping::QueueDiagnostics(const Frame& frame)
{
    ++diagnosticSnapshotCount;
    diagnosticsDirty = false;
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
                             [&](const MappingEntrance& entry) { return entry.exterior == door.exterior; }))
            {
                entrances.push_back({door.exterior, door.host, door.cell, door.outside, door.outsideYaw});
            }
        }
    }
    const auto path = settings.mappingLogDirectory / fmt::format("Windowsill-mapping-{:08X}.json", cell);
    // The writer holds no Draw, frame, or scene snapshot and can finish after the room closes.
    diagnosticWrite = ProcessLifetime<AsyncFileWriter>().Submit(
        path,
        [placement = placement, cell = cell, host = host, portal = doorPortal, volume = frame.hostVolume,
         entrance = frame.exteriorEntrance, owners = frame.hostOwners, shells = std::move(shells),
         entrances = std::move(entrances)]
        {
            const auto& surfaces = placement->surfaces;
            std::ostringstream data;
            WriteMappingSnapshot(data, cell, host, portal, volume, entrance, surfaces.inside, surfaces.outside,
                                 surfaces.insideSources, surfaces.outsideSources, placement->placements,
                                 placement->report, owners, shells, entrances);
            return std::move(data).str();
        },
        true);
    const auto& report = placement->report;
    spdlog::info("Queued window mapping snapshot: {} ({} interior levels/{} rows, {} exterior levels/{} rows)",
                 path.string(), report.interiorLevels.size(), report.interiorRows.size(),
                 report.exteriorLevels.size(), report.exteriorRows.size());
}

// Refresh active mesh captures and publish placements after all copies complete.
const std::vector<MappedWindow>& WindowMapping::Update(const Frame& frame, RenderDevice& gpu,
                                                       DrawBindings& bindings)
{
    if (snapshot.lock() != frame.exterior || cell != frame.cell || host != frame.host)
    {
        Reset();
        bindings.ClearExteriorAperture();
        snapshot = frame.exterior;
        cell = frame.cell;
        host = frame.host;
    }
    const auto& incompleteOwners = frame.exterior->incompletePlacementOwners;
    if (incompleteOwners.contains(frame.host) || std::ranges::any_of(frame.hostOwners, [&](RE::FormID owner)
        { return incompleteOwners.contains(owner); }))
    {
        // Keep the original glass when the budget could not retain the room's placement inputs.
        windows.clear();
        InvalidatePlacement();
        return windows;
    }
    bool canGenerateAperture = !bindings.PrepareApertures(frame.panes);
    if (diagnosticWrite.valid() &&
        diagnosticWrite.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        if (!diagnosticWrite.get())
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
    // Enumeration order is transient. Existing mesh identities keep their order between scans.
    std::ranges::sort(nextInterior);
    if (frame.host)
    {
        for (const auto& draw : frame.exterior->PlacementGeometry())
        {
            const bool attached = draw.glazingHost &&
                                  (draw.glazingHost == frame.host ||
                                   std::ranges::contains(frame.hostOwners, draw.glazingHost));
            if (!attached && draw.owner != frame.host && !std::ranges::contains(frame.hostOwners, draw.owner))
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
        for (const auto& draw : frame.exterior->PlacementGeometry())
        {
            if (!IsFacadeDetailDraw(draw) || draw.owner == frame.host ||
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
    const bool facadeChanged =
        nextExterior != exterior || nextFacades != facades || nextDetails != facadeDetails ||
        std::memcmp(&doorPortal, &frame.portal, sizeof(Mat4)) ||
        !SameVolume(facadeVolume, frame.hostVolume) || !SameVolume(entranceVolume, frame.entranceVolume) ||
        placementHeight.low != frame.interiorHeight.low || placementHeight.high != frame.interiorHeight.high ||
        placementHostOwners != frame.hostOwners ||
        entrance.has_value() != frame.exteriorEntrance.has_value() ||
        (entrance && frame.exteriorEntrance && Distance2(*entrance, *frame.exteriorEntrance) > 1);
    if (facadeChanged || nextInterior != interior)
    {
        if (facadeChanged)
        {
            windows.clear();
        }
        else
        {
            // A pane refresh can replace one mesh in an otherwise unchanged room.
            // Keep the published views for the meshes still present while placement runs.
            std::vector<bool> currentPanes(meshes.size());
            for (const auto index : nextInterior)
            {
                currentPanes[index] = true;
            }
            std::erase_if(windows, [&](const MappedWindow& window) { return !currentPanes[window.sourceMesh]; });
        }
        interior = std::move(nextInterior);
        exterior = std::move(nextExterior);
        facades = std::move(nextFacades);
        facadeDetails = std::move(nextDetails);
        doorPortal = frame.portal;
        facadeVolume = frame.hostVolume;
        entrance = frame.exteriorEntrance;
        entranceVolume = frame.entranceVolume;
        placementHeight = frame.interiorHeight;
        placementHostOwners = frame.hostOwners;
        InvalidatePlacement();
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
            for (auto& window : windows)
            {
                window.sourceMesh = remap[window.sourceMesh];
            }
            meshes = std::move(retained);
            InvalidatePlacement();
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
    if (waiting || !dirty)
    {
        return windows;
    }
    // Independent SRVs are refreshed periodically even when geometry is identical.
    // Rebind those resources without running the correspondence solver again.
    if (mappingDirty)
    {
        if (!placementWork.valid())
        {
            StartPlacement(frame, GatherPlacementSurfaces(frame));
            return windows;
        }
        if (placementWork.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        {
            return windows;
        }
        placement = std::make_shared<const PlacementResult>(placementWork.get());
        mappingDirty = false;
        diagnosticsDirty = true;
    }
    dirty = false;
    windows.clear();
    if (diagnosticsDirty && settings.mappingDiagnostics && !settings.mappingLogDirectory.empty())
    {
        QueueDiagnostics(frame);
    }
    const auto& surfaces = placement->surfaces;
    const auto& inside = surfaces.inside;
    const auto& outside = surfaces.outside;
    const auto& owners = surfaces.owners;
    const auto& revealIds = surfaces.revealIds;
    const auto& placements = placement->placements;
    const auto groups = SharedWindowDraws(placement->report.interiorOpenings, inside, owners, placements);
    size_t paired = 0, estimated = 0, unsupportedFacades = 0;
    for (size_t i = 0; i < placements.size(); ++i)
    {
        if (!placements[i].valid)
        {
            continue;
        }
        paired += placements[i].matched;
        estimated += placements[i].estimated;
        unsupportedFacades += !placements[i].facadeSupported;
        const auto* group = groups[i];
        if (group && group->pieces.front() != i)
        {
            continue;
        }
        const auto surface = group ? CombineWindowDraw(*group, inside) : inside[i];
        auto pane = meshes[owners[i]].draw;
        pane.center = surface.center;
        pane.radius = surface.radius;
        pane.ranges = surface.ranges;
        if (surface.estimatedAperture)
        {
            pane.autoAperture = false;
            pane.aperture = UINT_MAX;
        }
        const bool inherited = !placements[i].matched;
        const auto portal = FacadeWindowPortal(placements[i]);
        windows.push_back({std::move(pane), portal, inherited, placements[i].estimated});
        windows.back().sourceMesh = owners[i];
        windows.back().revealId = revealIds[i];
        windows.back().roomNormal = WindowUnit(surface.normal);
        windows.back().renderSize = {surface.width, surface.height, surface.frontDepth};
        if (surface.estimatedAperture)
        {
            // Inset each edge by one eighth of the surface's size to retain the border.
            const auto center = surface.center;
            const auto normal = windows.back().roomNormal;
            windows.back().apertureCenter = {center.x, center.y, center.z, .375f * surface.height};
            windows.back().apertureRight = {-normal.y, normal.x, 0, .375f * surface.width};
        }
        const auto exteriorIndex = static_cast<size_t>(placements[i].exterior);
        const float frameDepth =
            placements[i].matched && exteriorIndex < outside.size() ? outside[exteriorIndex].frontDepth : 0.f;
        windows.back().exteriorClearance =
            ExteriorGlazingClearance(placements[i], portal, windows.back().roomNormal, frameDepth);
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
