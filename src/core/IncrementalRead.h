// Read a complete resource in bounded steps without publishing partial data.
#pragma once
#include "core/IncrementalTask.h"
#include <cstdint>
#include <memory>

namespace ws
{
// Leave the caller's buffer empty on cancellation, missing input or a failed read.
template <class Reader>
IncrementalTask ReadIncrementally(std::unique_ptr<std::uint8_t[]>& output, std::uint32_t size, Reader read)
{
    output.reset();
    if (!size)
    {
        co_return;
    }
    constexpr std::uint32_t blockSize = 64 * 1024;
    auto bytes = std::make_unique_for_overwrite<std::uint8_t[]>(size);
    std::uint32_t offset = 0;
    while (offset < size)
    {
        co_await IncrementalTask::Pause{};
        const auto count = std::min(blockSize, size - offset);
        if (!read(bytes.get() + offset, count))
        {
            co_return;
        }
        offset += count;
    }
    output = std::move(bytes);
}
} // namespace ws
