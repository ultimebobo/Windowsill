# Third-party code and source

Windowsill's own source files are MIT licensed (see LICENSE). The distributed DLL statically links CommonLibSSE-NG v15.2.0, which is GPL-3.0-or-later with its Modding Exception and Linking Exception. The combined DLL is distributed on those GPL terms; the exceptions and full license text accompany it. Original CommonLib MIT notices are preserved as well.

The generated mod archive includes a corresponding-source ZIP under `Docs/Windowsill`, containing Windowsill's buildable source, the exact CommonLib source and the upstream source archives for the linked dependencies. It contains no Bethesda game assets or binaries. `SOURCE-MANIFEST.json` records the source revision and archive hashes. The source archive is also generated separately beside the mod archive. These generated distributions and dependency trees are excluded from Git.

| Dependency | Version used | License | Source |
| --- | --- | --- | --- |
| CommonLibSSE-NG | 15.2.0, `dec1be18b1880c1f643afedc0d01db0118d648f9` | GPL-3.0-or-later with exceptions; original MIT notices retained | https://github.com/alandtse/CommonLibSSE-NG |
| spdlog | 1.17.0 | MIT | https://github.com/gabime/spdlog |
| fmt | 12.1.0 | MIT | https://github.com/fmtlib/fmt |
| DirectXTK | October 2025 | MIT | https://github.com/microsoft/DirectXTK |
| rapidcsv | Header supplied with the dependency install; exact file and notice included | BSD-3-Clause | https://github.com/d99kris/rapidcsv |

The source build compiles CommonLib with SE and AE enabled, VR disabled, patch-safety trampoline support disabled, and no REX configuration parsers. No CommonLib source modifications are required. An optional prebuilt bundle must match the compiler toolset; building CommonLib from source avoids that mismatch.

Windows SDK, Direct3D, the Visual C++ runtime, SKSE64 and Skyrim are external runtime/development requirements and are not redistributed here.
