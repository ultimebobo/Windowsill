// Analyze window meshes and match their interior and exterior surfaces.
#pragma once
#include "rendering/RenderDevice.h"
#include "rendering/WindowRenderBounds.h"
#include "windows/WindowFacadeClamp.h"
#include <future>

namespace ws
{
class DrawBindings;
class LatestTaskWorker;

struct MappedWindow
{
    Draw pane;
    Mat4 portal;
    bool inferred{};
    bool estimated{};
    Vec3 roomNormal{};
    float exteriorClearance{};
    Float4 apertureCenter{}, apertureRight{};
    size_t sourceMesh{};
    std::uint64_t revealId{};
    WindowPaneSize renderSize{};
};
// Transform scene and light parameters from the door to this window.
inline bool AlignWindowParameters(RenderParams& params, const Mat4& doorPortal, const Mat4& windowPortal)
{
    Mat4 inverse{};
    if (!Inverse(windowPortal, inverse))
    {
        return false;
    }
    const auto toDoor = doorPortal * inverse;
    const auto toWindow = windowPortal * params.skyBasis;
    const auto sun =
        TransformDirection(toWindow, {params.sunDirection.x, params.sunDirection.y, params.sunDirection.z});
    const auto light = TransformDirection(
        toWindow, {params.lightDirection.x, params.lightDirection.y, params.lightDirection.z});
    params.sunDirection = {sun.x, sun.y, sun.z, 0};
    params.lightDirection = {light.x, light.y, light.z, 0};
    params.skyBasis = inverse;
    params.quality.z = std::sqrt(Distance2(TransformDirection(inverse, {1, 0, 0}), {}));
    params.hostVolume = params.hostVolume * toDoor;
    params.shadowView = params.shadowView * toDoor;
    params.previousShadowView = params.previousShadowView * toDoor;
    return true;
}
// Render-thread ownership: asynchronous readback of retained buffers, never
// engine nodes. Bounded batches overlap independent copies across world frames.
class WindowMapping
{
  public:
    // Use the active configuration for window selection and mapping diagnostics.
    explicit WindowMapping(const Config& settings);
    // Supply a worker with a lifetime that covers this mapping.
    WindowMapping(const Config& settings, LatestTaskWorker& worker);
    // Release mapped windows and pending staging resources.
    void Reset();
    // Report scheduled diagnostic snapshots for profiling repeated resource-only refreshes.
    std::size_t DiagnosticSnapshotCount() const
    {
        return diagnosticSnapshotCount;
    }
    // Refresh diagnostic output for a room whose placement is already available.
    void RequestDiagnostics()
    {
        dirty = diagnosticsDirty = true;
    }
    // Advance asynchronous analysis and return the available mapped windows.
    const std::vector<MappedWindow>& Update(const Frame& frame, RenderDevice& gpu, DrawBindings& bindings);

  private:
    struct Mesh
    {
        Draw draw;
        std::vector<WindowSurface> surfaces;
        std::vector<FramedWindowCircle> framedCircles;
        std::shared_ptr<const std::vector<FacadeTriangle>> walls;
        std::uint64_t firstRevealId{};
        bool ready{};
    };
    struct Readback
    {
        size_t mesh{};
        ComPtr<ID3D11Buffer> vertices, indices;
        ComPtr<ID3D11Texture2D> mask;
        bool facadeOnly{};
        std::uint64_t stagingBytes{};
    };
    struct MaterialReadback
    {
        ComPtr<ID3D11ShaderResourceView> diffuse, normal, environmentMask, glow, materialMask;
        ComPtr<ID3D11Texture2D> mask;
        bool srgb{};
        // Reuse a staging mask for independent views of the same exposed pixels.
        bool Matches(const Draw& draw) const;
    };
    struct PlacementSurfaces
    {
        std::vector<WindowSurface> inside, outside;
        std::vector<MappingSource> insideSources, outsideSources;
        std::vector<FramedWindowCircle> framedCircles;
        std::vector<size_t> owners;
        std::vector<std::uint64_t> revealIds;
    };
    struct PlacementResult
    {
        PlacementSurfaces surfaces;
        std::vector<WindowPlacement> placements;
        WindowMatchReport report;
    };
    // Queue readback of a wall mesh or a window mesh and its aperture.
    bool Start(size_t index, RenderDevice& gpu, DrawBindings& bindings, bool& canGenerateAperture,
               bool facadeOnly, std::uint64_t stagingBytes);
    // Poll staged resources and extract the mesh's opening surfaces.
    bool Finish(Readback& job, RenderDevice& gpu);
    // Queue replacement placements and forget any background result from the old inputs.
    void InvalidatePlacement();
    // Collect complete opening geometry in the order used to build the mapped draws.
    PlacementSurfaces GatherPlacementSurfaces(const Frame& frame) const;
    // Submit complete numeric geometry without transferring ownership of engine or GPU objects.
    void StartPlacement(const Frame& frame, PlacementSurfaces surfaces);
    // Queue background formatting and writing of a numeric mapping snapshot.
    void QueueDiagnostics(const Frame& frame);
    std::vector<Mesh> meshes;
    std::vector<Readback> pending;
    std::vector<MaterialReadback> materialReadbacks;
    std::vector<MappedWindow> windows;
    std::uint64_t nextRevealId{};
    std::weak_ptr<const Snapshot> snapshot;
    RE::FormID cell{}, host{};
    std::vector<size_t> interior, exterior, facades, facadeDetails;
    Mat4 doorPortal{};
    HostVolume facadeVolume;
    std::optional<Vec3> entrance;
    HostVolume entranceVolume;
    InteriorHeightRange placementHeight;
    std::vector<RE::FormID> placementHostOwners;
    std::future<bool> diagnosticWrite;
    std::size_t diagnosticSnapshotCount{};
    std::shared_ptr<const PlacementResult> placement;
    std::future<PlacementResult> placementWork;
    bool dirty{}, mappingDirty{true}, diagnosticsDirty{true};
    const Config& settings;
    LatestTaskWorker& worker;
    std::array<size_t, 6> loggedCounts{SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
};
} // namespace ws
