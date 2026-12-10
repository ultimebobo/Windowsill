// Classify geometry and material features supported by exterior capture.
#pragma once
#include "core/AssetPath.h"
#include <string_view>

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

// Wind weights and object-LOD vertex alpha are auxiliary material data.
inline constexpr bool IgnoreVertexOpacity(bool lighting, bool wind, bool objectLOD) noexcept
{
    return lighting && (wind || objectLOD);
}

// Preserve authored terrain faces and opposing layers on wind or cutout surfaces.
// Rendering the underside of coarse terrain can enclose and hide detailed mountain meshes.
inline constexpr bool CullSceneryBackFaces(bool lighting, bool wind, bool alphaTest, bool twoSided,
                                           bool landscape = false) noexcept
{
    return lighting && (landscape || wind || alphaTest) && !twoSided;
}

// Both segmented shape types share the sub-index range layout.
template <class Type> constexpr bool UsesSegmentedIndices(Type type) noexcept
{
    return type == Type::kSubIndexTriShape || type == Type::kSubIndexLandTriShape;
}

// Budget selection must retain the loaded skyline before local detail.
inline bool CaptureBefore(bool distantA, float distanceA, bool distantB, float distanceB)
{
    return distantA != distantB ? distantA : distanceA < distanceB;
}
// Called for static references. Large custom statics can form landmarks even
// when the mod installs their models outside the standard architecture folders.
inline bool IsExteriorStructure(std::string_view model, float radius)
{
    if (model.starts_with("meshes/"))
    {
        model.remove_prefix(7);
    }
    if (model.starts_with("lod/") || model.find("/lod/") != std::string_view::npos)
    {
        return false;
    }
    return radius >= 768 ||
           (radius >= 256 && (model.starts_with("architecture/") || model.starts_with("dungeons/")));
}
// BSGeometry::Type is an ordinal discriminator, even though CommonLib exposes
// it through EnumSet. Bit tests confuse static kTriShape (3) with instanced (10).
template <class Type> constexpr bool RequiresSeparateGeometryPipeline(Type type) noexcept
{
    return type == Type::kDynamicTriShape || type == Type::kMultiStreamInstanceTriShape;
}
} // namespace ws
