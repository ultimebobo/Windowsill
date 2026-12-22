# Third-party code and source

Windowsill's own source files are MIT licensed (see LICENSE). The distributed DLL statically links CommonLibSSE-NG v15.2.0, which is GPL-3.0-or-later with its Modding Exception and Linking Exception. The combined DLL is distributed on those GPL terms; the exceptions and full license text accompany it. Original CommonLib MIT notices are preserved as well.

The installable mod ZIP carries the license notices. The separate `Windowsill-<version>-source.zip` contains Windowsill's buildable source, the exact CommonLib source, and the upstream source archives for the linked dependencies. `SOURCE-MANIFEST.json` records the source revision and archive hashes. For online distribution, offer the source ZIP alongside the installable ZIP with equivalent download access. [GPLv3 section 6(d)](https://www.gnu.org/licenses/gpl-3.0.html#section6)

| Dependency | Version used | License | Source |
| --- | --- | --- | --- |
| CommonLibSSE-NG | 15.2.0, `dec1be18b1880c1f643afedc0d01db0118d648f9` | GPL-3.0-or-later with exceptions; original MIT notices retained | https://github.com/alandtse/CommonLibSSE-NG |
| spdlog | 1.17.0 | MIT | https://github.com/gabime/spdlog |
| fmt | 12.1.0 | MIT | https://github.com/fmtlib/fmt |
| DirectXTK | October 2025 | MIT | https://github.com/microsoft/DirectXTK |
| rapidcsv | Header supplied with the dependency install; exact file and notice included | BSD-3-Clause | https://github.com/d99kris/rapidcsv |
| OpenVR SDK | CommonLib's pinned submodule, `60eb187801956ad277f1cae6680e3a410ee0873b` | BSD-3-Clause | https://github.com/ValveSoftware/openvr |

The source build compiles CommonLib with SE, AE, and VR enabled, patch-safety trampoline support disabled, and no REX configuration parsers. The source archive includes the OpenVR header, import library, and license from the submodule. An optional prebuilt bundle must support all three runtimes and match the compiler toolset.

The Windows SDK, Direct3D, the Visual C++ runtime, SKSE64, SKSEVR, and Skyrim are external requirements.
