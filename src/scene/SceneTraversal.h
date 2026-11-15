// Traverse the loaded scene and read transforms, asset names, and geometry ownership.
#pragma once
#include "scene/SceneTypes.h"
#include "scene/SceneVisibility.h"
#include "core/AssetPath.h"
#include <RE/N/NiSwitchNode.h>

namespace ws
{
// Retain references under the engine's cell lock and inspect them after it is released.
template <class Enumerate>
std::vector<RE::NiPointer<RE::TESObjectREFR>> CollectSceneReferences(Enumerate enumerate)
{
    std::vector<RE::NiPointer<RE::TESObjectREFR>> references;
    enumerate([&](RE::TESObjectREFR* reference)
    {
        references.emplace_back(reference);
        return RE::BSContainer::ForEachResult::kContinue;
    });
    return references;
}

// Convert an engine point into a retained vector.
inline Vec3 ToVector(RE::NiPoint3 property)
{
    return {property.x, property.y, property.z};
}
// Convert an engine transform into the matrix used by the compositor.
inline Mat4 ToMatrix(const RE::NiTransform& transform)
{
    auto matrix = Mat4::Identity();
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
        {
            matrix.m[i][j] = transform.rotate.entry[i][j] * transform.scale;
        }
    }
    matrix.m[0][3] = transform.translate.x;
    matrix.m[1][3] = transform.translate.y;
    matrix.m[2][3] = transform.translate.z;
    return matrix;
}
// Normalize text used by case-insensitive asset lookups.
inline std::string Lowercase(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}
// Read the authored model path for a static or movable static.
inline std::string ModelName(RE::TESBoundObject* base)
{
    if (auto* stat = base->As<RE::TESObjectSTAT>())
    {
        return NormalizeAssetPath(stat->model.empty() ? "" : stat->model.c_str());
    }
    if (auto* movable = base->As<RE::BGSMovableStatic>())
    {
        return NormalizeAssetPath(movable->model.empty() ? "" : movable->model.c_str());
    }
    return {};
}
// Read the winning diffuse texture name from a lighting material.
inline std::string TextureName(RE::BSGeometry* geometry)
{
    auto* property = geometry->lightingShaderProp_cast();
    if (!property || !property->material)
    {
        return {};
    }
    auto* material = static_cast<RE::BSLightingShaderMaterialBase*>(property->material);
    if (material->diffuseTexture && !material->diffuseTexture->name.empty())
    {
        return Lowercase(material->diffuseTexture->name.c_str());
    }
    if (material->textureSet)
    {
        if (const auto* name = material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse))
        {
            return Lowercase(name);
        }
    }
    return {};
}
// Exclude editor markers regardless of the visibility policy of the current walk.
inline bool IsEditorMarker(const RE::TESBoundObject* base)
{
    return base && IsEditorMarker(base->GetFormType(), base->GetFormFlags());
}

namespace detail
{
// Traverse active geometry branches while checking inherited reference ownership.
template <class F>
void VisitGeometryAtDepth(RE::NiAVObject* object, RE::FormID owner, F&& visitor, unsigned depth,
                          GeometryVisibility visibility)
{
    if (!object || depth > 80)
    {
        return;
    }
    if (object->GetAppCulled() &&
        !VisitCulledBranch(visibility, depth == 0,
                           visibility == GeometryVisibility::IncludeStructureBounds && object->AsMultiBoundNode()))
    {
        return;
    }
    if (auto* ref = object->GetUserData())
    {
        if (ref->Is(RE::FormType::ActorCharacter) || IsEditorMarker(ref->GetBaseObject()))
        {
            return;
        }
        // A caller walking a known reference supplies authoritative ownership.
        // Do not replace it with inherited user data from a shared scene branch.
        if (!owner)
        {
            owner = ref->GetFormID();
        }
    }
    if (auto* geom = object->AsGeometry())
    {
        visitor(geom, owner);
    }
    if (auto* node = object->AsNode())
    {
        auto& children = node->GetChildren();
        if (visibility == GeometryVisibility::IncludeStructureBounds ||
            visibility == GeometryVisibility::IncludeAnimatedRoot)
        {
            if (const auto* selection = object->AsSwitchNode())
            {
                if (selection->index >= 0 && static_cast<unsigned>(selection->index) < children.capacity())
                {
                    VisitGeometryAtDepth(children[selection->index].get(), owner, visitor, depth + 1, visibility);
                }
                return;
            }
        }
        for (auto& child : children)
        {
            VisitGeometryAtDepth(child.get(), owner, visitor, depth + 1, visibility);
        }
    }
}
} // namespace detail
// Visit loaded geometry with the caller's culling policy.
template <class Visitor>
void VisitGeometry(RE::NiAVObject* object, RE::FormID owner, Visitor&& visitor,
                   GeometryVisibility visibility = GeometryVisibility::RespectCulling)
{
    detail::VisitGeometryAtDepth(object, owner, visitor, 0, visibility);
}
} // namespace ws
