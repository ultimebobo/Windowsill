// Match authored profiles and decide when a window needs texture detection.
#pragma once
#include "config/Aperture.h"
#include <limits>

namespace ws
{
struct WindowSelection
{
    bool candidate{};
    unsigned aperture{std::numeric_limits<unsigned>::max()};
};
// Mode 1 extends verified coverage; mode 2 also regenerates general atlas
// profiles from a replacer's pixels. Specific user overrides always win.
inline bool UseTextureAperture(const std::vector<ApertureProfile>& profiles, unsigned aperture, unsigned mode)
{
    if (!mode)
    {
        return false;
    }
    if (aperture >= profiles.size())
    {
        return true;
    }
    const auto& profile = profiles[aperture];
    return mode >= 2 && profile.model.empty() && profile.shape.empty() &&
           (profile.mask.empty() || profile.maskHasGlass);
}
// An explicit material/mesh profile is sufficient evidence of a candidate,
// even for assets with no "window" in their name. Exclusions always win.
inline WindowSelection SelectWindow(const std::vector<ApertureProfile>& profiles, const std::string& texture,
                                    const std::string& model, const std::string& shape,
                                    const std::vector<std::string>& include,
                                    const std::vector<std::string>& exclude)
{
    const auto name = NormalizeAssetPath(texture);
    const auto matches = [&](const auto& terms)
    {
        return std::any_of(
            terms.begin(), terms.end(), [&](const auto& term)
            { return !term.empty() && name.find(NormalizeAssetPath(term)) != std::string::npos; });
    };
    WindowSelection result;
    if (matches(exclude))
    {
        return result;
    }
    for (unsigned i = 0; i < profiles.size(); ++i)
    {
        const auto& profile = profiles[i];
        if (profile.texture == name && profile.Matches(name, model, shape))
        {
            // An empty authored mask suppresses discovery and avoids geometry capture.
            result.candidate = profile.mask.empty() || profile.maskHasGlass;
            result.aperture = i;
            return result;
        }
    }
    result.candidate = matches(include);
    return result;
}
} // namespace ws
