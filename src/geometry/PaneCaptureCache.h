// Reuse pane captures while their live geometry and material inputs remain unchanged.
#pragma once
#include "scene/SceneTypes.h"
#include "core/IncrementalTask.h"
#include "core/DeferredReleaseQueue.h"
#include <unordered_map>
#include <functional>

namespace ws
{
struct PaneCaptureInputs
{
    RE::NiPointer<RE::BSGeometry> geometry;
    std::string fingerprint;
    std::vector<ComPtr<ID3D11ShaderResourceView>> sourceViews;
};
// Read geometry and material state on the game thread, retaining inputs against pointer reuse.
PaneCaptureInputs ReadPaneCaptureInputs(RE::BSGeometry* geometry, RE::FormID owner, const std::string& model);

class PaneCaptureCache
{
  public:
    using ReadInputs = std::function<PaneCaptureInputs(RE::BSGeometry*, RE::FormID, const std::string&)>;
    // Accept a live input adapter or an engine-independent component fixture.
    explicit PaneCaptureCache(ReadInputs readInputs, DeferredReleaseQueue* retirement = nullptr)
        : retainedEntries(retirement), readInputs(std::move(readInputs))
    {
    }
    // Mark captures visited by the next complete cell scan.
    void BeginScan()
    {
        ++generation;
    }
    // Return a retained draw only if every supported capture input still matches.
    const Draw* Find(RE::BSGeometry* geometry, RE::FormID owner, const std::string& model);
    // Retain a selected pane and the input views used to verify it on later scans.
    void Store(RE::BSGeometry* geometry, const Draw& draw);
    // Release captures absent from the completed scan, one at a time.
    IncrementalTask EndScan();
    // Invalidate inputs immediately and retire their owners after a settings or cell change.
    void Clear()
    {
        retainedEntries.Clear();
    }

  private:
    struct Entry
    {
        PaneCaptureInputs inputs;
        Draw draw;
        unsigned generation{};
    };
    DeferredContainer<std::unordered_map<RE::BSGeometry*, Entry>> retainedEntries;
    unsigned generation{};
    ReadInputs readInputs;
};
} // namespace ws
