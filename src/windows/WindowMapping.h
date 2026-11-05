#pragma once
#include "rendering/RenderDevice.h"
#include "windows/FacadeMapping.h"

namespace ws
{
struct MappedWindow
{
    Draw pane;
    Mat4 portal;
    bool inferred{};
    bool estimated{};
    Mat4 revealView{};
    Float4 revealPlane{};
};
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
// engine nodes. At most one mesh copy is started per Present.
class WindowMapping
{
  public:
    explicit WindowMapping(const Config& settings) : settings(settings) {}
    void Reset();
    const std::vector<MappedWindow>& Update(const Frame& frame, RenderDevice& gpu);

  private:
    struct Mesh
    {
        Draw draw;
        std::vector<WindowSurface> surfaces;
        std::vector<FramedWindowCircle> framedCircles;
        bool ready{};
    };
    struct Readback
    {
        size_t mesh{};
        ComPtr<ID3D11Buffer> vertices, indices;
        ComPtr<ID3D11Texture2D> mask;
    };
    bool Start(size_t index, RenderDevice& gpu);
    bool Finish(RenderDevice& gpu);
    std::vector<Mesh> meshes;
    std::optional<Readback> pending;
    std::vector<MappedWindow> windows;
    std::weak_ptr<const Snapshot> snapshot;
    RE::FormID cell{}, host{};
    std::vector<size_t> interior, exterior;
    Mat4 doorPortal{};
    HostVolume facadeVolume;
    std::optional<Vec3> entrance;
    std::optional<size_t> mappingDigest;
    bool dirty{};
    const Config& settings;
    std::array<size_t, 5> loggedCounts{SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
};
} // namespace ws
