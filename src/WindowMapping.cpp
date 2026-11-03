#include "WindowMapping.h"
#include "WindowPolicy.h"
#include "TextureAperture.h"

namespace ws
{
namespace
{
bool SameMesh(const Draw& a, const Draw& b)
{
    return a.vertices == b.vertices && a.indices == b.indices && a.owner == b.owner && a.stride == b.stride &&
           std::memcmp(&a.world, &b.world, sizeof(Mat4)) == 0 && a.ranges.size() == b.ranges.size() &&
           std::equal(a.ranges.begin(), a.ranges.end(), b.ranges.begin(),
                      [](auto x, auto y) { return x.first == y.first && x.count == y.count; });
}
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
} // namespace
void WindowMapping::Reset()
{
    pending.reset();
    meshes.clear();
    windows.clear();
    interior.clear();
    exterior.clear();
    snapshot.reset();
    cell = host = 0;
    dirty = false;
    loggedCounts = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
}
bool WindowMapping::Start(size_t index, RenderDevice& gpu)
{
    Readback job;
    job.mesh = index;
    const auto& draw = meshes[index].draw;
    bool valid = draw.autoAperture || draw.aperture < settings.apertures.size();
    if (valid && draw.autoAperture)
    {
        ComPtr<ID3D11ShaderResourceView> mask;
        valid =
            SUCCEEDED(MakeTextureAperture(gpu.device.Get(), gpu.context.Get(), gpu.apertureCS.Get(),
                                          draw.diffuse.Get(), draw.normal.Get(), draw.diffuseSRGB, &mask));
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
    }
    if (!valid || !CopyBuffer(draw.vertices.Get(), job.vertices, gpu) ||
        !CopyBuffer(draw.indices.Get(), job.indices, gpu))
    {
        meshes[index].ready = true;
        return false;
    }
    pending = std::move(job);
    return true;
}
bool WindowMapping::Finish(RenderDevice& gpu)
{
    D3D11_MAPPED_SUBRESOURCE vertices{}, indices{}, mask{};
    auto& job = *pending;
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
    if (SUCCEEDED(vr) && SUCCEEDED(ir) && SUCCEEDED(mr))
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
            const auto* profile = mesh.draw.aperture < settings.apertures.size()
                                      ? &settings.apertures[mesh.draw.aperture]
                                      : nullptr;
            std::vector<std::uint8_t> glass;
            if (mesh.draw.hasUV && mesh.draw.uvOffset + 4 <= mesh.draw.stride)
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
            // Unprofiled/failed materials must not match opaque trim. GlassOnly
            // is the sole profile allowed to identify a surface without UVs.
            if (!glass.empty() || (profile && profile->glassOnly && !mesh.draw.autoAperture))
            {
                mesh.surfaces = SplitWindowSurfaces(positions, triangles, mesh.draw.ranges, glass);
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
    pending.reset();
    dirty = true;
    return true;
}
const std::vector<MappedWindow>& WindowMapping::Update(const Frame& frame, RenderDevice& gpu)
{
    if (snapshot.lock() != frame.exterior || cell != frame.cell || host != frame.host)
    {
        Reset();
        snapshot = frame.exterior;
        cell = frame.cell;
        host = frame.host;
    }
    const auto obtain = [&](const Draw& draw)
    {
        const auto found = std::find_if(meshes.begin(), meshes.end(),
                                        [&](const auto& item) { return SameMesh(item.draw, draw); });
        if (found != meshes.end() && found->draw.diffuse == draw.diffuse && found->draw.normal == draw.normal)
        {
            return static_cast<size_t>(found - meshes.begin());
        }
        auto source = draw;
        const auto selected = SelectWindow(settings.apertures, source.texture, source.model, source.shape,
                                           settings.include, settings.exclude);
        source.aperture = selected.aperture;
        source.autoAperture = UseTextureAperture(settings.apertures, source.aperture, settings.autoApertures);
        if (found != meshes.end())
        {
            // Discovery publishes fresh independent SRVs every second. Reuse
            // the numeric geometry analysis while binding the current views.
            if (found->draw.diffuse != source.diffuse || found->draw.normal != source.normal)
            {
                found->draw = std::move(source);
                dirty = true;
            }
            return static_cast<size_t>(found - meshes.begin());
        }
        if (meshes.size() >= 512)
        {
            return size_t{512};
        }
        meshes.push_back({std::move(source)});
        dirty = true;
        return meshes.size() - 1;
    };
    std::vector<size_t> nextInterior, nextExterior;
    for (const auto& draw : frame.panes)
    {
        if (const auto index = obtain(draw); index < 512)
        {
            nextInterior.push_back(index);
        }
    }
    if (frame.host)
    {
        for (const auto& draw : frame.exterior->geometry)
        {
            if (draw.owner == frame.host && draw.windowCandidate)
            {
                if (const auto index = obtain(draw); index < 512)
                {
                    nextExterior.push_back(index);
                }
            }
        }
    }
    if (nextInterior != interior || nextExterior != exterior ||
        std::memcmp(&doorPortal, &frame.portal, sizeof(Mat4)))
    {
        interior = std::move(nextInterior);
        exterior = std::move(nextExterior);
        doorPortal = frame.portal;
        dirty = true;
        windows.clear();
    }
    if (pending)
    {
        Finish(gpu);
    }
    if (!pending)
    {
        std::vector<bool> used(meshes.size());
        for (const auto* list : {&interior, &exterior})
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
            for (auto* list : {&interior, &exterior})
            {
                for (auto& index : *list)
                {
                    index = remap[index];
                }
            }
            meshes = std::move(retained);
            windows.clear();
            dirty = true;
        }
    }
    // Do not publish partial assignments: adding a later window must not steal
    // an already visible correspondence during initial readback.
    for (const auto* list : {&exterior, &interior})
    {
        for (const auto index : *list)
        {
            if (!meshes[index].ready)
            {
                if (!pending)
                {
                    Start(index, gpu);
                }
                return windows;
            }
        }
    }
    if (!dirty)
    {
        return windows;
    }
    dirty = false;
    windows.clear();
    std::vector<WindowSurface> inside, outside;
    std::vector<size_t> owners;
    for (const auto index : interior)
    {
        for (const auto& surface : meshes[index].surfaces)
        {
            if (inside.size() < 256)
            {
                inside.push_back(surface);
                owners.push_back(index);
            }
        }
    }
    for (const auto index : exterior)
    {
        for (const auto& surface : meshes[index].surfaces)
        {
            if (outside.size() < 256)
            {
                outside.push_back(surface);
            }
        }
    }
    const auto matches = MatchWindows(inside, outside, doorPortal);
    const float scale = std::sqrt(Distance2(TransformDirection(doorPortal, {1, 0, 0}), {}));
    for (size_t i = 0; i < matches.size(); ++i)
    {
        if (matches[i] < 0)
        {
            continue;
        }
        const auto& source = outside[matches[i]];
        auto pane = meshes[owners[i]].draw;
        pane.center = inside[i].center;
        pane.radius = inside[i].radius;
        pane.ranges = inside[i].ranges;
        windows.push_back({std::move(pane), WindowPortal(inside[i], source, doorPortal, scale)});
    }
    const std::array counts{windows.size(), inside.size(), outside.size()};
    if (counts != loggedCounts || settings.diagnostics)
    {
        spdlog::info("Window alignment {:08X}: {} matched of {} interior surfaces, {} exterior surfaces on "
                     "shell {:08X}; unmatched glass retained",
                     cell, windows.size(), inside.size(), outside.size(), host);
    }
    loggedCounts = counts;
    return windows;
}
} // namespace ws
