// Declare resumable exterior capture and its completed snapshot.
#pragma once
#include "config/Config.h"
#include "geometry/GeometryCapture.h"
#include "core/IncrementalTask.h"
#include "core/PerformanceProfiler.h"
#include "core/DeferredReleaseQueue.h"

namespace ws
{
struct ExteriorCapture
{
    std::shared_ptr<Snapshot> snapshot;
    SelectionStats selection;
    profiling::CaptureStage profilingStage{profiling::CaptureStage::None};
};
// Build an unpublished snapshot in resumable steps; it becomes usable when the task completes.
IncrementalTask CaptureExteriorSnapshot(ExteriorCapture& result, RE::PlayerCharacter& player, RE::TES& tes,
                                        const Config& settings, WeatherTransition& transition,
                                        RetainedTextureCache& textures, DeferredReleaseQueue& retirement);
// Summarize texture-view coverage for a completed exterior snapshot.
void LogTextureDiagnostics(const Snapshot& snapshot);
} // namespace ws
