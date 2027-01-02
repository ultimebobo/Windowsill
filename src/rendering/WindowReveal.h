// Fade newly mapped panes over the original glass independently of viewing direction.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>

namespace ws
{
class WindowReveal
{
  public:
    using Clock = std::chrono::steady_clock;

    // Drop reveal history when the room closes or the exterior snapshot changes.
    void Reset()
    {
        starts.clear();
        elapsed = {};
        previousFrame = {};
    }

    // Start every newly mapped window together and advance even when all are offscreen.
    template <class Window>
    void Advance(std::span<const Window> mapped, Clock::time_point now)
    {
        if (previousFrame)
        {
            // A loading hitch or paused game must not consume the fade in a single frame.
            elapsed += std::clamp(now - *previousFrame, Clock::duration::zero(), maxFrameStep);
        }
        previousFrame = now;
        for (const auto& window : mapped)
        {
            starts.try_emplace(window.revealId, elapsed);
        }
    }

    // Sample the readiness fade for either eye without changing it.
    float Opacity(std::uint64_t id) const
    {
        const auto start = starts.find(id);
        if (start == starts.end())
        {
            return 0;
        }
        const float progress = std::min(1.f, std::chrono::duration<float>(elapsed - start->second) /
                                                std::chrono::duration<float>(fadeDuration));
        return progress * progress * (3 - 2 * progress);
    }

  private:
    static constexpr auto fadeDuration = std::chrono::milliseconds(400);
    static constexpr auto maxFrameStep = std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(50));
    std::unordered_map<std::uint64_t, Clock::duration> starts;
    Clock::duration elapsed{};
    std::optional<Clock::time_point> previousFrame;
};
} // namespace ws
