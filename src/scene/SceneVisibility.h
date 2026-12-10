// Decide which loaded references and culled scene branches may supply geometry.
#pragma once
#include <RE/F/FormTypes.h>
#include <RE/T/TESFurniture.h>
#include <RE/T/TESObjectACTI.h>
#include <RE/T/TESObjectDOOR.h>
#include <RE/T/TESObjectSTAT.h>

namespace ws
{
// Reject actor references before retaining roots that can later lose their user data.
inline constexpr bool CanCaptureReferenceGeometry(RE::FormType type)
{
    return type != RE::FormType::ActorCharacter;
}

// Read the Creation Kit's Is Marker flag on the base record types that define it.
inline constexpr bool IsEditorMarker(RE::FormType type, std::uint32_t flags)
{
    switch (type)
    {
    case RE::FormType::Static:
        return (flags & RE::TESObjectSTAT::RecordFlags::kIsMarker) != 0;
    case RE::FormType::Activator:
        return (flags & RE::TESObjectACTI::RecordFlags::kIsMarker) != 0;
    case RE::FormType::Door:
        return (flags & RE::TESObjectDOOR::RecordFlags::kIsMarker) != 0;
    case RE::FormType::Furniture:
        return (flags & RE::TESFurniture::RecordFlags::kIsMarker) != 0;
    default:
        return false;
    }
}

enum class GeometryVisibility
{
    RespectCulling,
    IncludeStructureBounds,
    IncludeAnimatedRoot,
    IncludeCulled
};

// Recognize the limited exceptions to app culling in each scene walk.
inline constexpr bool VisitCulledBranch(GeometryVisibility visibility, bool root, bool multiBound)
{
    switch (visibility)
    {
    case GeometryVisibility::IncludeCulled:
        return true;
    case GeometryVisibility::IncludeStructureBounds:
        return root || multiBound;
    case GeometryVisibility::IncludeAnimatedRoot:
        return root;
    default:
        return false;
    }
}

// Recover loaded tree bounds and animated static roots while preserving hidden child meshes.
inline constexpr GeometryVisibility ExteriorDetailVisibility(bool staticDetail, bool animated,
                                                             bool tree = false)
{
    if (tree)
    {
        return GeometryVisibility::IncludeStructureBounds;
    }
    return staticDetail && animated ? GeometryVisibility::IncludeAnimatedRoot : GeometryVisibility::RespectCulling;
}
} // namespace ws
