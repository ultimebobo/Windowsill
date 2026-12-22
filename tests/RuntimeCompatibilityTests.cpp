// Exercise Windowsill's startup admission with the packed runtime values passed by SKSE.
#include "plugin/RuntimeCompatibility.h"
#include "TestSupport.h"

namespace
{
// Present a synthetic SKSE load interface to the same admission function used by the plugin.
bool RuntimeAdmitted(std::uint32_t packedVersion, bool isEditor = false)
{
    SKSE::Impl::SKSEInterface interface{};
    interface.runtimeVersion = packedVersion;
    interface.isEditor = isEditor;
    const auto* skse = reinterpret_cast<const SKSE::LoadInterface*>(&interface);
    return ws::CanLoadRuntime(*skse);
}

// Preserve the store marker in SKSE's GOG versions when checking startup admission.
void CheckGogRuntimes()
{
    test::Require(RuntimeAdmitted(0x010649B1), "GOG 1.6.1179 was rejected at plugin startup");
    test::Require(RuntimeAdmitted(0x01062931), "GOG 1.6.659 was rejected at plugin startup");
    test::Require(RuntimeAdmitted(0x01064921), "GOG 1.6.1170 was rejected at plugin startup");
}

// Admit desktop engine families without maintaining a second per-build list alongside Address Library.
void CheckDesktopRuntimes()
{
    for (const auto version : {0x01050610u, 0x01062800u, 0x01064920u, 0x01070630u, 0x01070680u})
    {
        test::Require(RuntimeAdmitted(version), "an existing desktop runtime was rejected");
    }
    test::Require(RuntimeAdmitted(0x010646A0), "desktop admission still requires a per-build allowlist");
}

// Keep runtime-family admission independent of the store field in SKSE's packed version.
void CheckStoreMarkers()
{
    for (const auto store : {0u, 1u, 2u})
    {
        test::Require(RuntimeAdmitted(0x010649B0 | store), "the store marker changed runtime admission");
        test::Require(!RuntimeAdmitted(0x010649B0 | store, true), "the editor was admitted as a game runtime");
    }
}

// Admit the SKSEVR game runtime and reject neighboring 1.4 builds and the editor.
void CheckVrRuntime()
{
    test::Require(RuntimeAdmitted(0x010400F0), "Skyrim VR 1.4.15 was rejected at plugin startup");
    test::Require(!RuntimeAdmitted(0x010400F0, true), "the VR editor was admitted as a game runtime");
    test::Require(!RuntimeAdmitted(0x010400E0), "an unsupported Skyrim VR runtime was admitted");
}

// Reject the editor and invalid runtime families before installing integrations.
void CheckUnsupportedHosts()
{
    test::Require(!RuntimeAdmitted(0x01064920, true), "the editor was admitted as a game runtime");
    test::Require(!RuntimeAdmitted(0), "an unspecified runtime was admitted");
    test::Require(!RuntimeAdmitted(0x02064920), "an unknown engine generation was admitted");
}
} // namespace

// Run startup admission regressions without launching Skyrim or installing hooks.
int main()
{
    return test::Run({{"GOG runtime admission", CheckGogRuntimes},
                      {"desktop runtime admission", CheckDesktopRuntimes},
                      {"VR runtime admission", CheckVrRuntime},
                      {"store-independent runtime admission", CheckStoreMarkers},
                      {"unsupported host rejection", CheckUnsupportedHosts}});
}
