// Track surviving glass samples per eye without waiting for the GPU.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <unordered_map>

namespace ws
{
class WindowOcclusion
{
  public:
    // Forget panes that left the view so returning panes always get a fresh draw.
    void BeginView()
    {
        std::erase_if(panes, [&](const auto& entry) { return entry.second.lastSeen != frame; });
        ++frame;
    }

    // Only skip scenery on recent evidence that no glass samples survived.
    bool NeedsScenery(ID3D11DeviceContext& immediate, std::uint64_t id)
    {
        auto& pane = panes[id];
        pane.lastSeen = frame;
        if (pane.pending)
        {
            UINT64 samples{};
            const auto result = immediate.GetData(pane.query.Get(), &samples, sizeof(samples),
                                                  D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result != S_FALSE)
            {
                pane.pending = false;
                pane.hidden = result == S_OK && samples == 0;
            }
        }
        return !pane.hidden || frame - pane.measured > 4;
    }

    // Measure the production glass draw or its transparent probe, reusing completed queries.
    template <class Draw>
    void Measure(ID3D11Device& device, ID3D11DeviceContext& context, std::uint64_t id, Draw draw)
    {
        auto& pane = panes.at(id);
        const D3D11_QUERY_DESC descriptor{D3D11_QUERY_OCCLUSION, 0};
        if (pane.pending || (!pane.query && FAILED(device.CreateQuery(&descriptor, &pane.query))))
        {
            draw();
            return;
        }
        context.Begin(pane.query.Get());
        draw();
        context.End(pane.query.Get());
        pane.pending = true;
        pane.measured = frame;
    }

  private:
    struct Pane
    {
        Microsoft::WRL::ComPtr<ID3D11Query> query;
        std::uint64_t lastSeen{}, measured{};
        bool pending{}, hidden{};
    };
    std::unordered_map<std::uint64_t, Pane> panes;
    std::uint64_t frame{};
};
} // namespace ws
