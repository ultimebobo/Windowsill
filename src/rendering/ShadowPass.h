// Declare the exterior shadow cache and its bounded update passes.
#pragma once
#include "rendering/DrawBindings.h"
#include "rendering/ShadowPolicy.h"

namespace ws
{
// Owns the three-map generation/publication cycle, including bounded draw batches.
class ShadowPass final
{
  public:
    // Allocate the resources for the three shadow generations.
    bool Initialize(ID3D11Device* device);
    // Discard the in-progress generation when the current room becomes inactive.
    void ResetPending()
    {
        pendingShadowFrame.reset();
    }
    // Advance shadow generation and bind the completed maps for composition.
    bool Render(const std::shared_ptr<const Frame>& packet, RenderDevice& gpu, DrawBindings& bindings,
                RenderParams& params, const D3D11_VIEWPORT& viewport, double animationElapsed);

  private:
    // Render the next budgeted set of shadow casters.
    void RenderPendingBatch(const Frame& frame, RenderDevice& gpu, DrawBindings& bindings,
                            RenderParams& params, const D3D11_VIEWPORT& viewport, double animationElapsed);
    // Swap the completed generation into use and start its blend.
    void PublishCompleted(bool sameShadowScene, std::chrono::steady_clock::time_point now);
    ComPtr<ID3D11Texture2D> shadowTexture;
    ComPtr<ID3D11DepthStencilView> shadowDSV;
    ComPtr<ID3D11ShaderResourceView> shadowSRV;
    ComPtr<ID3D11Texture2D> pendingShadowTexture;
    ComPtr<ID3D11DepthStencilView> pendingShadowDSV;
    ComPtr<ID3D11ShaderResourceView> pendingShadowSRV;
    ComPtr<ID3D11Texture2D> previousShadowTexture;
    ComPtr<ID3D11DepthStencilView> previousShadowDSV;
    ComPtr<ID3D11ShaderResourceView> previousShadowSRV;
    std::shared_ptr<const Frame> pendingShadowFrame;
    ShadowCursor shadowCursor;
    Float4 pendingShadowLight{};
    Mat4 pendingShadowView{};
    Mat4 previousShadowView{};
    std::chrono::steady_clock::time_point shadowPublished{};
    float shadowBlendSeconds{0.1f};
    bool pendingShadowComplete{};
    bool shadowHasPrevious{};
    std::weak_ptr<const Snapshot> shadowSnapshot;
    Float4 shadowLight{};
    Mat4 cachedShadowView{};
    Mat4 shadowPortal{};
    RE::FormID shadowCell{};
};
} // namespace ws
