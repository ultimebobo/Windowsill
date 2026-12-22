// Spread the first exterior submissions across world frames and blend in each new view.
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
        started.clear();
    }

    // Admit the closest new view on this frame and reuse one opacity for both eyes.
    template <class Window>
    std::vector<RevealedWindow<Window>> Advance(std::span<const Window* const> visible,
                                                Vec3 playerPosition, Clock::time_point now)
    {
        const Window* nearest = nullptr;
        float nearestDistance = 0;
        for (const auto* window : visible)
        {
            if (started.contains(window->revealId))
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
            started.emplace(nearest->revealId, now);
        }

        constexpr float fadeSeconds = 0.18f;
        std::vector<RevealedWindow<Window>> revealed;
        revealed.reserve(visible.size());
        for (const auto* window : visible)
        {
            if (const auto start = started.find(window->revealId); start != started.end())
            {
                const float elapsed = std::chrono::duration<float>(now - start->second).count();
                const float weight = std::clamp(elapsed / fadeSeconds, 0.f, 1.f);
                const float opacity = weight * weight * (3 - 2 * weight);
                if (opacity > 0)
                {
                    revealed.push_back({window, opacity});
                }
            }
        }
        return revealed;
    }

  private:
    std::unordered_map<std::uint64_t, Clock::time_point> started;
};
} // namespace ws
