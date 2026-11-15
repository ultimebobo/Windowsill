// Gate scene capture and presentation while Skyrim moves the player between cells.
#pragma once
#include <cstdint>

namespace ws
{
// The engine can begin loading before the loading menu opens.
inline bool CellAvailable(bool loading, bool attached, bool matchesWorld)
{
    return !loading && attached && matchesWorld;
}

class SceneTransition
{
  public:
    enum class State
    {
        Waiting,
        Arrived,
        Stable
    };

    // Allow discovery only after two consecutive samples of the attached destination.
    State Observe(std::uint32_t cell, bool available)
    {
        if (!available)
        {
            candidate = active = 0;
            return State::Waiting;
        }
        if (cell == active)
        {
            return State::Stable;
        }
        if (cell != candidate)
        {
            candidate = cell;
            return State::Waiting;
        }
        active = cell;
        return State::Arrived;
    }

  private:
    std::uint32_t candidate{}, active{};
};
} // namespace ws
