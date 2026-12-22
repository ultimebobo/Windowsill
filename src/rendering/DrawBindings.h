// Bind surface or aperture draws and cache the active interior's glass coverage and categories.
#pragma once
#include "rendering/RenderDevice.h"
#include "rendering/RetainedTexture.h"
#include "core/IncrementalTask.h"

namespace ws
{
// Select ordinary material opacity or the aperture coverage used by room-window passes.
enum class DrawCoverage
{
    Material,
    Aperture
};

class DrawBindings final
{
  public:
    // Use the render pipeline's device and aperture settings.
    DrawBindings(RenderDevice& gpu, const Config& settings) : gpu(gpu), settings(settings) {}
    // Advance one active material job or start the next interior material.
    bool PrepareApertures(const std::vector<Draw>& panes);
    // Find a generated or failed result for a captured material.
    std::optional<ID3D11ShaderResourceView*> FindAutomaticAperture(const Draw& draw,
                                                                   bool includeExterior = false) const;
    // Request a mask for a facade material after interior work has gone idle.
    void RequestExteriorAperture(const Draw& draw);
    // Cancel facade work when the retained exterior or its entrance changes.
    void ClearExteriorAperture();
    // Release cached material masks and cancel outstanding analysis when a room closes.
    void ClearApertures();
    // Upload frame and material constants for the next draw.
    bool Upload(const RenderParams& params);
    // Bind a positioned capture, requiring aperture resources only for room-window passes.
    bool PrepareDraw(const Draw& draw, const Mat4& model, RenderParams& params, double animationElapsed,
                     DrawCoverage coverage = DrawCoverage::Material, std::span<const Mat4> skin = {});
    // Bind water and upload its animated normal layers and reflection parameters.
    bool PrepareWater(const Draw& draw, const Mat4& model, RenderParams& params, double elapsed);
    // Submit the draw's retained triangle ranges.
    void DrawRanges(const Draw& draw);
    // Apply the draw's captured alpha blending.
    bool BlendSurface(const Draw& draw);

  private:
    // Bind geometry and material textures, plus coverage resources when requested by the pass.
    bool Bind(const Draw& draw, DrawCoverage coverage);
    // Reuse or rasterize a manual aperture for both palette analysis and composition.
    ID3D11ShaderResourceView* ProfileAperture(unsigned index);
    RenderDevice& gpu;
    const Config& settings;
    std::unordered_map<unsigned, ComPtr<ID3D11BlendState>> surfaceBlends;
    std::unordered_map<std::uint64_t, ComPtr<ID3D11InputLayout>> layouts;
    std::unordered_map<unsigned, ComPtr<ID3D11ShaderResourceView>> masks;
    struct TextureMask
    {
        ComPtr<ID3D11ShaderResourceView> diffuse, normal, environmentMask, glow, materialMask, mask,
            stainedGlass;
        bool srgb{}, automatic{};
        unsigned aperture{UINT_MAX};
        // Match loaded material pixels, including the exposed mip, independently of fallback coverage.
        bool MatchesMaterial(const Draw& d) const
        {
            return srgb == d.diffuseSRGB && SameTexture2DView(diffuse.Get(), d.diffuse.Get()) &&
                   SameTexture2DView(normal.Get(), d.normal.Get()) &&
                   SameTexture2DView(environmentMask.Get(), d.apertureEnvironmentMask.Get()) &&
                   SameTexture2DView(glow.Get(), d.apertureGlow.Get()) &&
                   SameTexture2DView(materialMask.Get(), d.apertureMaterialMask.Get());
        }
        // Invalidate palette coverage when switching between manual and automatic aperture inputs.
        bool Matches(const Draw& d) const
        {
            return aperture == d.aperture && automatic == d.autoAperture && MatchesMaterial(d);
        }
    };
    struct ApertureJob
    {
        TextureMask material;
        std::string texture;
        HRESULT result{E_FAIL};
        bool exterior{};
        IncrementalTask task;
    };
    // Start analysis with retained inputs so an SRV refresh cannot invalidate a suspended job.
    void StartAperture(const Draw& draw, bool exterior);
    // Cache the result and schedule the glass palette after aperture generation is complete.
    void PublishAperture();
    std::vector<TextureMask> textureMasks;
    std::optional<TextureMask> exteriorMask;
    std::unique_ptr<ApertureJob> apertureJob;
};
} // namespace ws
