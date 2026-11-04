#pragma once
#include "rendering/DrawBindings.h"
#include "rendering/ShadowPolicy.h"

namespace ws
{
// Owns the three-map generation/publication cycle, including bounded draw batches.
class ShadowPass final
{
  public:
    bool Initialize(ID3D11Device* device);
    void ResetPending()
    {
        pendingShadowFrame.reset();
    }
    bool Render(const std::shared_ptr<const Frame>& packet, RenderDevice& gpu, DrawBindings& bindings,
                const Config& settings, RenderParams& params, const D3D11_VIEWPORT& viewport,
                double animationElapsed);

  private:
    void RenderPendingBatch(const Frame& frame, RenderDevice& gpu, DrawBindings& bindings,
                            RenderParams& params, const D3D11_VIEWPORT& viewport, double animationElapsed);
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
    RE::FormID shadowCell{};
};
} // namespace ws
