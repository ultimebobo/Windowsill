// Find optional VR terrain-manager globals in the loaded Address Library mappings.
#pragma once

#include <RE/N/NiNode.h>
#include <REL/IDDB.h>
#include <SKSE/Version.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace ws
{
using TerrainLODRoot = RE::NiPointer<RE::NiNode>;
using TerrainLODGlobals = std::array<TerrainLODRoot*, 4>;

// Resolve the four VR LOD globals, including the 1.4.15 master root when its ID is absent.
inline TerrainLODGlobals FindVRTerrainLODGlobals(std::span<const REL::IDDB::mapping_t> mappings,
                                                std::uintptr_t imageBase, REL::Version productVersion)
{
    // VR uses the SE IDs for these BGSTerrainManager globals when the library defines them.
    constexpr std::array ids{516173u, 516174u, 516170u, 516172u};
    TerrainLODGlobals globals{};
    for (std::size_t index = 0; index < ids.size(); ++index)
    {
        const auto mapping = std::ranges::find(mappings, ids[index], &REL::IDDB::mapping_t::id);
        if (mapping != mappings.end() && mapping->offset != 0)
        {
            globals[index] = reinterpret_cast<TerrainLODRoot*>(imageBase + mapping->offset);
        }
    }
    if (!globals.back() && productVersion == SKSE::RUNTIME_VR_1_4_15)
    {
        // The upstream comparison pairs SE 0x142F23EA0 (ID 516172) with VR 0x142FE8D90.
        // https://github.com/alandtse/skyrim_vr_address_library/blob/v0.323.0/sse_vr.csv
        constexpr std::uintptr_t masterRootOffset = 0x2FE8D90;
        globals.back() = reinterpret_cast<TerrainLODRoot*>(imageBase + masterRootOffset);
    }
    return globals;
}
} // namespace ws
