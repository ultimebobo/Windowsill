// Share immutable authored aperture masks between frozen capture configurations.
#pragma once
#include "config/Aperture.h"
#include <memory>
#include <utility>

namespace ws
{
class ApertureProfiles
{
  public:
    // Expose the immutable catalog to the existing selection and rendering pipeline.
    operator const std::vector<ApertureProfile>&() const
    {
        return Read();
    }
    // Return the number of authored profiles without copying their masks.
    std::size_t size() const
    {
        return Read().size();
    }
    // Read a profile without allowing a capture to mutate shared configuration.
    const ApertureProfile& operator[](std::size_t index) const
    {
        return Read()[index];
    }
    // Publish a newly loaded catalog; existing captures keep their original version.
    ApertureProfiles& operator=(std::vector<ApertureProfile> profiles)
    {
        values = std::make_shared<const std::vector<ApertureProfile>>(std::move(profiles));
        return *this;
    }
    // Discard this configuration's catalog without modifying existing captures.
    void clear()
    {
        values.reset();
    }
    // Append an explicitly authored profile while preserving published catalogs.
    void push_back(const ApertureProfile& profile)
    {
        auto replacement = Read();
        replacement.push_back(profile);
        *this = std::move(replacement);
    }

  private:
    // Represent the default empty catalog without an allocation on every capture.
    const std::vector<ApertureProfile>& Read() const
    {
        static const std::vector<ApertureProfile> empty;
        return values ? *values : empty;
    }
    std::shared_ptr<const std::vector<ApertureProfile>> values;
};
} // namespace ws
