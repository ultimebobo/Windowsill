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
// Mode 1 fills in missing masks. Mode 2 also regenerates general nonempty masks.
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
// A verified profile can identify any texture name. Exclusions always win.
inline WindowSelection SelectWindow(const std::vector<ApertureProfile>& profiles, const std::string& texture,
                                    const std::optional<TextureDigest>& digest,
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
        if (profile.Matches(digest, model, shape))
        {
            // An empty authored mask suppresses discovery and avoids geometry capture.
            result.candidate = profile.mask.empty() || profile.maskHasGlass;
            result.aperture = i;
            return result;
        }
    }
    // A glow card or auxiliary mask can be bound to a diffuse slot on its own
    // mesh. Keep it out of automatic discovery while honoring authored profiles.
    const bool auxiliaryTexture = name.ends_with("_g.dds") || name.ends_with("_mask.dds") ||
                                  name.ends_with("_em.dds") || name.ends_with("_m.dds");
    result.candidate = !auxiliaryTexture && matches(include);
    return result;
}
} // namespace ws
