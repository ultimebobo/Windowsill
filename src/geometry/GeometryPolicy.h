#pragma once
#include "core/AssetPath.h"

namespace ws
{
// Heat-haze materials store distortion vectors in their diffuse slot. They
// cannot be rendered as an ordinary colored surface without an opaque purple blob.
inline bool UnsupportedRefraction(bool refraction, bool temporaryRefraction)
{
    return refraction || temporaryRefraction;
}
// Atmospheric/glow sheets require angle and scene-depth fades to conceal their
// mesh boundaries. Until those effect passes are reproduced, omit them rather
// than retaining an unfaded (and potentially frozen) white plane. These flags
// have this meaning on effect materials, not ordinary lighting materials.
inline bool UnsupportedEffectFades(bool effect, bool falloff, bool softEffect)
{
    return effect && (falloff || softEffect);
}
// LOD materials can occur on ordinary static meshes, without an LOD shader
// flag. Match an explicit asset directory, not arbitrary "lod" substrings or
// texture dimensions: a small regular texture is still legitimate scenery.
inline bool IsObjectLODProxy(bool objectLOD, bool landscape, std::string texture)
{
    if (landscape)
    {
        return false;
    }
    texture = NormalizeAssetPath(std::move(texture));
    return objectLOD || texture.starts_with("lod/") || texture.find("/lod/") != std::string::npos;
}
// Budget selection must retain the loaded skyline before local detail.
inline bool CaptureBefore(bool distantA, float distanceA, bool distantB, float distanceB)
{
    return distantA != distantB ? distantA : distanceA < distanceB;
}
// BSGeometry::Type is an ordinal discriminator, even though CommonLib exposes
// it through EnumSet. Bit tests confuse static kTriShape (3) with instanced (10).
template <class Type> constexpr bool RequiresSeparateGeometryPipeline(Type type) noexcept
{
    return type == Type::kDynamicTriShape || type == Type::kMultiStreamInstanceTriShape;
}
} // namespace ws
