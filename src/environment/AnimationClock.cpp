// Track engine animation time across pauses, freezes, and loading screens.
#include "environment/AnimationClock.h"
#include "environment/EnvironmentSampling.h"
#include "core/ProcessLifetime.h"

namespace ws
{
// Advance the shared clock only while engine animation should run.
double AnimationTime(bool suspended)
{
    struct SynchronizedClock
    {
        std::mutex mutex;
        AnimationClock clock{std::chrono::steady_clock::now()};
    };
    auto& state = ProcessLifetime<SynchronizedClock>();
    std::scoped_lock lock(state.mutex);
    const auto now = std::chrono::steady_clock::now();
    auto* ui = RE::UI::GetSingleton();
    const auto* main = RE::Main::GetSingleton();
    const bool paused = suspended || (ui && ui->GameIsPaused());
    const bool frozen = main && main->GetRuntimeData().freezeTime;
    const float multiplier = paused || frozen ? 1 : RE::BSTimer::QGlobalTimeMultiplier();
    return state.clock.Advance(now, paused, frozen, multiplier);
}
} // namespace ws
