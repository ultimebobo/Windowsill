// Compute complete SHA-256 digests in bounded read-and-hash steps on the calling thread.
#pragma once
#include "core/IncrementalTask.h"
#include "core/PerformanceProfiler.h"
#include <Windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace ws
{
using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256Hash
{
  public:
    // Open private hashing handles so cancellation cannot affect another capture.
    Sha256Hash()
    {
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
        {
            BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
        }
    }
    // Release hashing handles on completion, failure, or coroutine cancellation.
    ~Sha256Hash()
    {
        if (hash)
        {
            BCryptDestroyHash(hash);
        }
        if (algorithm)
        {
            BCryptCloseAlgorithmProvider(algorithm, 0);
        }
    }
    Sha256Hash(const Sha256Hash&) = delete;
    Sha256Hash& operator=(const Sha256Hash&) = delete;
    // Hash only the bytes read in this step; never include coroutine suspension in timing.
    bool Update(std::uint8_t* bytes, ULONG count)
    {
        profiling::Scope hashing(profiling::Phase::DdsHash, count);
        return hash && BCRYPT_SUCCESS(BCryptHashData(hash, bytes, count, 0));
    }
    // Publish a digest only after the caller has supplied all expected bytes.
    std::optional<Sha256Digest> Finish()
    {
        Sha256Digest digest{};
        return hash && BCRYPT_SUCCESS(
                           BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0))
                   ? std::optional{digest}
                   : std::nullopt;
    }

  private:
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
};

// Let the capture scheduler inspect its budget between every 64 KiB of input.
template <class Reader>
IncrementalTask HashIncrementally(std::optional<Sha256Digest>& result, std::uint32_t remaining, Reader read)
{
    result.reset();
    Sha256Hash hash;
    std::array<std::uint8_t, 64 * 1024> buffer;
    while (remaining > 0)
    {
        co_await IncrementalTask::Pause{};
        const auto count = std::min(remaining, static_cast<std::uint32_t>(buffer.size()));
        if (!read(buffer.data(), count) || !hash.Update(buffer.data(), count))
        {
            co_return;
        }
        remaining -= count;
    }
    result = hash.Finish();
}
} // namespace ws
