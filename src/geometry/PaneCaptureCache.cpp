// Reuse selected pane draws through an explicit live-input adapter and evict absent captures gradually.
#include "geometry/PaneCaptureCache.h"

namespace ws
{
// Reuse a pane only while its geometry, texture views, and material inputs match exactly.
const Draw* PaneCaptureCache::Find(RE::BSGeometry* geometry, RE::FormID owner, const std::string& model)
{
    auto& entries = retainedEntries.Get();
    const auto found = entries.find(geometry);
    if (found == entries.end())
    {
        return nullptr;
    }
    auto inputs = readInputs(geometry, owner, model);
    if (inputs.fingerprint.empty() || inputs.fingerprint != found->second.inputs.fingerprint)
    {
        return nullptr;
    }
    found->second.generation = generation;
    return &found->second.draw;
}
// Keep successful captures and source owners alive to prevent pointer-reuse cache hits.
void PaneCaptureCache::Store(RE::BSGeometry* geometry, const Draw& draw)
{
    auto inputs = readInputs(geometry, draw.owner, draw.model);
    if (inputs.fingerprint.empty())
    {
        return;
    }
    retainedEntries.Get().insert_or_assign(geometry, Entry{std::move(inputs), draw, generation});
}
// Evict panes removed or replaced since the preceding completed discovery pass.
IncrementalTask PaneCaptureCache::EndScan()
{
    auto& entries = retainedEntries.Get();
    for (auto current = entries.begin(); current != entries.end();)
    {
        co_await IncrementalTask::Pause{};
        if (current->second.generation != generation)
        {
            current = entries.erase(current);
        }
        else
        {
            ++current;
        }
    }
}
} // namespace ws
