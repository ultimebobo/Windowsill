// Traverse the loaded scene and read transforms, asset names, and geometry ownership.
#pragma once
#include "scene/SceneTypes.h"
#include "scene/SceneVisibility.h"
#include "core/AssetPath.h"
#include "core/EngineClass.h"
#include "core/IncrementalTask.h"
#include "core/PerformanceProfiler.h"
#include <type_traits>
#include <RE/N/NiSwitchNode.h>

namespace ws
{
// Retain references under the engine's cell lock and inspect them after it is released.
template <class Enumerate>
std::vector<RE::NiPointer<RE::TESObjectREFR>> CollectSceneReferences(Enumerate enumerate)
{
    std::vector<RE::NiPointer<RE::TESObjectREFR>> references;
    enumerate(
        [&](RE::TESObjectREFR* reference)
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
// Verify the material's lighting base before accessing its common fields.
inline const RE::BSLightingShaderMaterialBase* GeometryLightingMaterial(RE::BSGeometry* geometry)
{
    const auto* property =
        CheckedEngineCast<RE::BSLightingShaderProperty>(geometry->GetGeometryRuntimeData().shaderProperty.get());
    return property ? CheckedEngineCast<RE::BSLightingShaderMaterialBase>(property->material) : nullptr;
}
// Read the winning diffuse texture name from a lighting material.
inline std::string TextureName(const RE::BSLightingShaderMaterialBase& material)
{
    if (material.diffuseTexture && !material.diffuseTexture->name.empty())
    {
        return Lowercase(material.diffuseTexture->name.c_str());
    }
    if (material.textureSet)
    {
        if (const auto* name = material.textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse))
        {
            return Lowercase(name);
        }
    }
    return {};
}
// Resolve a geometry's verified lighting material to its diffuse texture name.
inline std::string TextureName(RE::BSGeometry* geometry)
{
    const auto* material = GeometryLightingMaterial(geometry);
    return material ? TextureName(*material) : std::string{};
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
                           visibility == GeometryVisibility::IncludeStructureBounds &&
                               object->AsMultiBoundNode()))
    {
        return;
    }
    if (auto* ref = object->GetUserData())
    {
        if (!CanCaptureReferenceGeometry(ref->GetFormType()) || IsEditorMarker(ref->GetBaseObject()))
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
                    VisitGeometryAtDepth(children[selection->index].get(), owner, visitor, depth + 1,
                                         visibility);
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
// Visit one node at a time without retaining child iterators across engine updates.
template <class Visitor>
IncrementalTask VisitGeometryIncrementally(RE::NiPointer<RE::NiAVObject> object, RE::FormID owner,
                                           Visitor visitor, GeometryVisibility visibility, unsigned depth = 0)
{
    co_await IncrementalTask::Pause{};
    if (!object || depth > 80)
    {
        co_return;
    }
    if (object->GetAppCulled() &&
        !VisitCulledBranch(visibility, depth == 0,
                           visibility == GeometryVisibility::IncludeStructureBounds &&
                               object->AsMultiBoundNode()))
    {
        co_return;
    }
    if (auto* reference = object->GetUserData())
    {
        if (!CanCaptureReferenceGeometry(reference->GetFormType()) || IsEditorMarker(reference->GetBaseObject()))
        {
            co_return;
        }
        if (!owner)
        {
            owner = reference->GetFormID();
        }
    }
    if (auto* geometry = object->AsGeometry())
    {
        if constexpr (std::is_same_v<std::invoke_result_t<Visitor, RE::BSGeometry*, RE::FormID>,
                                     IncrementalTask>)
        {
            co_await visitor(geometry, owner);
        }
        else
        {
            visitor(geometry, owner);
        }
    }
    if (auto* node = object->AsNode())
    {
        if (visibility == GeometryVisibility::IncludeStructureBounds ||
            visibility == GeometryVisibility::IncludeAnimatedRoot)
        {
            if (const auto* selection = object->AsSwitchNode())
            {
                const auto index = selection->index;
                if (index >= 0 && static_cast<unsigned>(index) < node->GetChildren().capacity())
                {
                    co_await VisitGeometryIncrementally(node->GetChildren()[index], owner, visitor,
                                                        visibility, depth + 1);
                }
                co_return;
            }
        }
        for (unsigned index = 0; index < node->GetChildren().capacity(); ++index)
        {
            co_await IncrementalTask::Pause{};
            auto child = node->GetChildren()[index];
            if (child)
            {
                co_await VisitGeometryIncrementally(std::move(child), owner, visitor, visibility, depth + 1);
            }
        }
    }
}

// Copy references under one cell lock at a time, retaining the capture's original search centre.
inline IncrementalTask CollectExteriorReferences(RE::TES& tes, RE::TESWorldSpace& world, RE::NiPoint3 origin,
                                                 float radius,
                                                 std::vector<RE::NiPointer<RE::TESObjectREFR>>& references)
{
    const auto length = tes.gridCells ? tes.gridCells->length : 0;
    for (unsigned x = 0; x < length; ++x)
    {
        for (unsigned y = 0; y < length; ++y)
        {
            co_await IncrementalTask::Pause{};
            auto* cell = tes.gridCells ? tes.gridCells->GetCell(x, y) : nullptr;
            const auto* coordinates = cell ? cell->GetCoordinates() : nullptr;
            if (!cell || !cell->IsAttached() || !coordinates)
            {
                continue;
            }
            const auto position = RE::NiPoint2{coordinates->worldX, coordinates->worldY};
            if (position.x >= origin.x + radius || position.x + 4096 <= origin.x - radius ||
                position.y >= origin.y + radius || position.y + 4096 <= origin.y - radius)
            {
                continue;
            }
            const auto before = references.size();
            profiling::Scope enumeration(profiling::Phase::CellEnumeration);
            cell->ForEachReferenceInRange(origin, radius,
                                          [&](RE::TESObjectREFR* reference)
                                          {
                                              references.emplace_back(reference);
                                              return RE::BSContainer::ForEachResult::kContinue;
                                          });
            enumeration.Finish();
            profiling::Count(profiling::Phase::ReferencesCollected, references.size() - before);
        }
    }
    co_await IncrementalTask::Pause{};
    if (auto* skyCell = world.GetSkyCell())
    {
        const auto before = references.size();
        profiling::Scope enumeration(profiling::Phase::CellEnumeration);
        skyCell->ForEachReferenceInRange(origin, radius,
                                         [&](RE::TESObjectREFR* reference)
                                         {
                                             references.emplace_back(reference);
                                             return RE::BSContainer::ForEachResult::kContinue;
                                         });
        enumeration.Finish();
        profiling::Count(profiling::Phase::ReferencesCollected, references.size() - before);
    }
}
// Visit loaded geometry with the caller's culling policy.
template <class Visitor>
void VisitGeometry(RE::NiAVObject* object, RE::FormID owner, Visitor&& visitor,
                   GeometryVisibility visibility = GeometryVisibility::RespectCulling)
{
    detail::VisitGeometryAtDepth(object, owner, visitor, 0, visibility);
}
} // namespace ws
