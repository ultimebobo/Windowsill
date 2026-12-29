// Declare resource budgeting for synchronous fixtures and resumable scene capture.
#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"
#include "core/IncrementalTask.h"
#include "core/DeferredReleaseQueue.h"

namespace ws
{
// Charge shared resources once and preserve retention priorities while yielding between candidates.
IncrementalTask RetainWithinBudgetIncrementally(Snapshot& snapshot, const Config& settings,
                                               DeferredReleaseQueue* retirement = nullptr,
                                               RE::BSGraphics::Renderer* renderer = nullptr);
// Run the same resource accounting and retention priorities to completion for offline callers.
void RetainWithinBudget(Snapshot& snapshot, const Config& settings);
} // namespace ws
