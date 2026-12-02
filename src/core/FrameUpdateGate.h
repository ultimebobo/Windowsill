// Admit at most one cooperative capture slice per engine graphics frame.
#pragma once
#include <cstdint>
#include <optional>

namespace ws
{
class FrameUpdateGate
{
  public:
    // Ignore duplicate task-pump callbacks within a frame, including after counter wraparound.
    bool Enter(std::uint32_t frame)
    {
        if (previous && *previous == frame)
        {
            return false;
        }
        previous = frame;
        return true;
    }
    // Allow the first frame after a save reset, even if its counter repeats.
    void Reset()
    {
        previous.reset();
    }

  private:
    std::optional<std::uint32_t> previous;
};
} // namespace ws
