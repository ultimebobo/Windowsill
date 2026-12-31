// Pace exterior submissions and fade each new window view over the original glass.
#pragma once
#include "core/PortalMath.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace ws
{
template <class Window> struct RevealedWindow
{
    const Window* window;
    float opacity;
};

class WindowReveal
{
  public:
    using Clock = std::chrono::steady_clock;
    // Drop reveal history when the room closes or the exterior snapshot changes.
    void Reset()
    {
        fades.clear();
        lastFrameTime = {};
        frameNumber = 0;
    }

    // Admit the closest new view on this frame and reuse one opacity for both eyes.
    template <class Window>
    std::vector<RevealedWindow<Window>> Advance(std::span<const Window* const> visible,
                                                Vec3 playerPosition, Clock::time_point now)
    {
        using namespace std::chrono_literals;
        constexpr auto fadeDuration = std::chrono::duration_cast<Clock::duration>(400ms);
        constexpr auto maxFrameStep = std::chrono::duration_cast<Clock::duration>(50ms);
        // A loading hitch or paused game must not consume the fade in a single frame.
        const auto frameStep = std::clamp(now - lastFrameTime, Clock::duration::zero(), maxFrameStep);
        lastFrameTime = now;
        const auto previousFrame = frameNumber++;

        const Window* nearest = nullptr;
        float nearestDistance = 0;
        for (const auto* window : visible)
        {
            if (fades.contains(window->revealId))
            {
                continue;
            }
            const auto distance = Distance2(window->pane.center, playerPosition);
            if (!nearest || distance < nearestDistance)
            {
                nearest = window;
                nearestDistance = distance;
            }
        }
        if (nearest)
        {
            fades.emplace(nearest->revealId, Fade{{}, frameNumber});
        }

        std::vector<RevealedWindow<Window>> revealed;
        revealed.reserve(visible.size());
        for (const auto* window : visible)
        {
            if (const auto it = fades.find(window->revealId); it != fades.end())
            {
                auto& fade = it->second;
                // Advance only after a frame in view so partially revealed panes resume smoothly.
                if (fade.lastVisibleFrame == previousFrame)
                {
                    fade.elapsed = std::min(fade.elapsed + frameStep, fadeDuration);
                }
                fade.lastVisibleFrame = frameNumber;
                const float progress = std::chrono::duration<float>(fade.elapsed) /
                                       std::chrono::duration<float>(fadeDuration);
                const float opacity = progress * progress * (3 - 2 * progress);
                if (opacity > 0)
                {
                    revealed.push_back({window, opacity});
                }
            }
        }
        return revealed;
    }

  private:
    struct Fade
    {
        Clock::duration elapsed{};
        std::uint64_t lastVisibleFrame{};
    };

    std::unordered_map<std::uint64_t, Fade> fades;
    Clock::time_point lastFrameTime{};
    std::uint64_t frameNumber{};
};
} // namespace ws
