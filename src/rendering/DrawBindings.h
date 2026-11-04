#pragma once
#include "rendering/RenderDevice.h"
#include "rendering/RetainedTexture.h"

namespace ws
{
class DrawBindings final
{
  public:
    DrawBindings(RenderDevice& gpu, const Config& settings) : gpu(gpu), settings(settings) {}
    void PrepareApertures(const std::vector<Draw>& panes);
    void ClearApertures()
    {
        textureMasks.clear();
    }
    bool Upload(const RenderParams& params);
    bool PrepareDraw(const Draw& draw, const Mat4& model, RenderParams& params, double animationElapsed);
    void DrawRanges(const Draw& draw);
    bool BlendSurface(const Draw& draw);

  private:
    bool Bind(const Draw& draw);
    RenderDevice& gpu;
    const Config& settings;
    std::unordered_map<unsigned, ComPtr<ID3D11BlendState>> surfaceBlends;
    std::unordered_map<std::uint64_t, ComPtr<ID3D11InputLayout>> layouts;
    std::unordered_map<unsigned, ComPtr<ID3D11ShaderResourceView>> masks;
    struct TextureMask
    {
        ComPtr<ID3D11ShaderResourceView> diffuse, normal, mask;
        bool srgb{};
        bool Matches(const Draw& d) const
        {
            return srgb == d.diffuseSRGB && SameTexture2DView(diffuse.Get(), d.diffuse.Get()) &&
                   SameTexture2DView(normal.Get(), d.normal.Get());
        }
    };
    std::vector<TextureMask> textureMasks;
};
} // namespace ws
