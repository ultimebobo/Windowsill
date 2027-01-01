// Declare resource budgeting for synchronous fixtures and resumable scene capture.
#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"
#include "core/IncrementalTask.h"
#include "core/DeferredReleaseQueue.h"

namespace ws
{
// Share the staging limit between allocation, scenery discovery and late glazing capture.
inline std::size_t CaptureCandidateLimit(const Config& settings)
{
    return std::size_t{settings.maxDraws} * 4;
}

// Charge shared resources once and preserve retention priorities while yielding between candidates.
IncrementalTask RetainWithinBudgetIncrementally(Snapshot& snapshot, const Config& settings,
                                               DeferredReleaseQueue* retirement = nullptr,
                                               RE::BSGraphics::Renderer* renderer = nullptr);
// Run the same resource accounting and retention priorities to completion for offline callers.
void RetainWithinBudget(Snapshot& snapshot, const Config& settings);
} // namespace ws
