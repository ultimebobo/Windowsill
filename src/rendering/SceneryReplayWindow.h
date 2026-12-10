// Identify the window actually visible on screen before recording its scenery inputs.
#pragma once
#include "rendering/RenderDevice.h"

namespace ws
{
struct ReplayWindowKey
{
    Vec3 center;
    Mat4 portal;
};

// Select the pane contributing the most visible glass pixels, using production glass-pass queries.
class SceneryReplayWindow
{
  public:
    // Drop measurements when the user requests a new capture or changes rooms.
    void Reset()
    {
        candidates.clear();
        selected.reset();
    }

    // Start measuring only when no previous frame's queries are outstanding.
    bool NeedsMeasurement() const
    {
        return candidates.empty() && !selected;
    }

    // Report whether a visible pane has been identified by completed GPU work.
    bool Ready() const
    {
        return selected.has_value();
    }

    // Compare scene-derived pane placement, without storing a cell or window override.
    bool Matches(ReplayWindowKey key) const
    {
        if (!selected || Distance2(selected->center, key.center) > .0001f)
        {
            return false;
        }
        for (unsigned row = 0; row < 4; ++row)
        {
            for (unsigned column = 0; column < 4; ++column)
            {
                if (std::abs(selected->portal.m[row][column] - key.portal.m[row][column]) > .0001f)
                {
                    return false;
                }
            }
        }
        return true;
    }

    // Count samples surviving the actual aperture and room-depth tests while preserving the draw.
    template <class DrawPane> void Measure(RenderDevice& gpu, ReplayWindowKey key, DrawPane drawPane)
    {
        D3D11_QUERY_DESC descriptor{D3D11_QUERY_OCCLUSION, 0};
        ComPtr<ID3D11Query> query;
        if (candidates.size() >= 256 || FAILED(gpu.device->CreateQuery(&descriptor, &query)))
        {
            drawPane();
            return;
        }
        gpu.context->Begin(query.Get());
        drawPane();
        gpu.context->End(query.Get());
        candidates.push_back({key, std::move(query)});
    }

    // Poll completed queries without flushing or blocking the next world frame.
    void Poll(ID3D11DeviceContext& context)
    {
        if (candidates.empty() || selected)
        {
            return;
        }
        std::optional<ReplayWindowKey> best;
        std::uint64_t maximumSamples = 0;
        for (const auto& candidate : candidates)
        {
            std::uint64_t samples{};
            const auto result = context.GetData(candidate.query.Get(), &samples, sizeof(samples),
                                                D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result == S_FALSE)
            {
                return;
            }
            if (SUCCEEDED(result) && samples > maximumSamples)
            {
                maximumSamples = samples;
                best = candidate.key;
            }
        }
        selected = best;
        candidates.clear();
    }

  private:
    struct Candidate
    {
        ReplayWindowKey key;
        ComPtr<ID3D11Query> query;
    };
    std::vector<Candidate> candidates;
    std::optional<ReplayWindowKey> selected;
};
} // namespace ws
