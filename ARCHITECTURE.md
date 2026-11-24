# Scene capture and rendering

`Scene.cpp` coordinates game-thread updates. `Renderer.cpp` checks the current room and passes the active scene targets to the render pipeline. Both accept their dependencies explicitly. `Get()` wires the production instances together and keeps their engine/GPU resources alive until process exit.

## Source layout

Includes use paths relative to `src` (for example, `scene/Scene.h`). Each component keeps its headers and implementations together. CMake mirrors these folders in the Visual Studio source tree.

| Folder | Contents |
| --- | --- |
| `src/plugin/` | SKSE entry point and plugin wiring |
| `src/core/` | Precompiled header, shared math, asset paths, task scheduling and process lifetime |
| `src/config/` | Settings and authored aperture profiles |
| `src/scene/` | Scene contracts, discovery, exterior capture and capture budgets |
| `src/geometry/` | Mesh capture, geometry policies, bounds, billboards and effect animation |
| `src/environment/` | Environment observations, engine adapters, weather layers and animation clock |
| `src/rendering/` | D3D resources, scene hook, shaders, render passes and retained textures |
| `src/windows/` | Window alignment, facade correspondence, mapping diagnostics and aperture masks |

## Responsibilities

| Component | Owns |
| --- | --- |
| `Config` | INI parsing and aperture-profile loading |
| `Scene` | Update cadence, entrance continuity, reset serialization and frame publication |
| `SceneDiscovery` | Entrance recovery, building shells and interior window discovery |
| `GeometryCapture` | Conversion of supported engine geometry, materials and animation into retained draws |
| `ExteriorCapture` | Exterior traversal, candidate ordering and capture diagnostics |
| `CaptureBudget` | Shared-resource accounting and skyline/detail retention priorities |
| `FrameSource` | The single operation needed by a frame consumer |
| `SceneRenderHook` | The world-to-image-space call in `Main::Draw` |
| `RenderDevice` | Shaders, fixed pipeline states and size-dependent targets |
| `DrawBindings` | Vertex layouts, material bindings, parameter uploads and aperture caches |
| `ShadowPass` | Bounded shadow generation and publication of completed maps |
| `WindowAlignment` | Glass-triangle selection, coplanar surface extraction and upright portal/culling math |
| `WindowCircles` | Bounded normal-line consensus for complete circular rooms and exterior framing |
| `FacadeMapping` | Physical openings, sill levels, signed wall rows, shape contexts, Hungarian row assignment, monotone sequence alignment and aperture scale |
| `MappingSnapshot` | Engine-independent numeric input/hierarchy/assignment JSON for correspondence diagnosis |
| `WindowMapping` | Render-thread asynchronous geometry/mask readback, cached numeric window surfaces and current pane bindings |
| `RenderPipeline` | Frame preparation and the ordered entry-plane, sky, scenery, weather and glass passes |
| `PipelineStateGuard` | Restoring the game's graphics context, including early returns and exceptions |
| `Environment` sampling entry points | Wiring production sources to the sampling policies |
| `EnvironmentPolicy` | Weather blending, live-palette precedence and retained exterior lighting references |
| `EnvironmentSource` / `EngineEnvironment` | The scalar observation contract and its Skyrim adapter |
| `WeatherLayers` | Cloud slot selection and bounded precipitation settings through narrow source interfaces |
| `EngineWeatherLayers` | Reading cloud/particle records and loading game textures |
| `AnimationClock` | Pause/freeze-aware animation time, with engine state sampled in its adapter |

`SceneTypes.h` contains the shared data contracts. `EnvironmentSampling.h` exposes the game-thread environment adapter. `Windowsill.h` remains the plugin's compatibility entry point; implementation components include their own dependencies.

Environment policy consumes value observations through `EnvironmentSource`, without engine objects or singleton lookups. Cloud records, precipitation records and textures have separate source interfaces, so a consumer only requires the operations it uses. Engine adapters supply those contracts; test sources exercise the same policies without Skyrim. Live sky colors can replace sky slots without replacing exterior fog or ambient light, and indoor observations cannot change the retained outdoor sun/wind reference.

## SOLID boundaries

- **Single responsibility:** capture, budgeting, discovery, resource creation, presentation hooks, material binding and shadow scheduling have separate owners. The coordinators express the workflow through named operations.
- **Open/closed:** another frame producer implements `FrameSource` without changing rendering. Existing range, window, projection and shadow policies remain independent of the coordinators. Material conversion and render-pass changes have local extension points rather than requiring edits throughout scene scheduling and presentation.
- **Liskov substitution:** a frame source returns a shared, immutable frame or an empty pointer when unavailable. Consumers retain ownership for the entire render. `Scene` implements this contract; implementation classes are not inheritance extension points.
- **Interface segregation:** the renderer depends on `GetFrame()` alone. It does not require scene ticking, reset, entrance discovery or capture operations.
- **Dependency inversion:** `Renderer` accepts `FrameSource&`; components accept configuration and GPU dependencies explicitly. Singleton access is confined to production wiring and the adapters that read engine state. Configuration and frame providers must outlive the components receiving their references.

## Execution and lifetime

Game-thread updates and reset share `updateMutex`. Only frame publication and retrieval use the shorter frame mutex. Published frames retain their exterior snapshot, so a new capture cannot invalidate an in-flight presentation.

Captured draws also retain each unique `NiSourceTexture` owner. `RetainedTexture.h` creates Windowsill-owned SRVs over the original GPU resources, preserving view dimensions, formats and exposed mips. Draw member order releases those views before source texture owners. Weather texture loading uses the same view-creation helper. Captured pixels are shared rather than copied; budget accounting still deduplicates the underlying resources and charges per-draw owner-pointer storage.

Frames carry the primary entrance shell plus substantially overlapping connected owners (up to 16), combined oriented bounds and the exterior entrance position. `HostGeometry` tests box axes with a 32-unit overlap requirement. Window discovery uses the connected owners, including separate entrance and main-hall pieces. `DiscoverShells` collects numeric `buildingEntrances` over the full shell-discovery radius, separately from transition-door resolution. Connectivity stops at a shell independently entered into another interior unless it also has an entrance into the current interior. This boundary prevents overlap chains from merging neighboring houses while retaining unclaimed wings and towers.

The render hook composites into `kMAIN` at the handoff from world rendering to image-space processing, then forwards the engine call. The final glass draw blends only RGB and follows the active dynamic-resolution viewport. The depth lookup clamps to the rendered portion of `kMAIN` depth. Private color, depth, and aperture allocations follow the scene texture size and stay stable when the render viewport changes.

All 18 runtime shader entry points are compiled with strictness and optimization level 3 during the CMake build by `WindowsillShaderCompiler`. Generated bytecode headers are embedded in the DLL, including the feature-capture and material-classification shaders created on first use. Source/compiler changes regenerate the headers, and compilation failures stop the build and remove incomplete output. Interior entry creates D3D shader objects directly from these bytes; it does not invoke the HLSL compiler or need an on-disk shader cache. Offline analysis and independent shader tests can still compile source.

Automatic aperture masks use texture-resource identity plus view format, exposed mip range and sRGB interpretation, including the optional normal map. Independent retained SRVs from different shapes or periodic discovery share the same mask. Resource and view changes require a new one. Generation remains bounded to one new material per world frame. Scenery and precipitation use private exterior depth. Precipitation uses a screen-space glass mask, and final glass composition tests room visibility. Each of the surrounding four game-depth texels is compared with the pane plane at that texel's centre, using screen-space depth derivatives. The configured normalized-depth tolerance is also capped at 0.25 game units perpendicular to the triangle, using the inverse camera projection. This physical cap prevents nearby trim and separate panes from passing the depth test as the camera moves away. Bilinear weights reconstruct visibility coverage while preserving the individual depth tests. Solid foreground occludes the view and mixed border pixels receive fractional coverage.

Render order is explicit in `RenderPipeline::Render`. `WindowMapping` submits batches of up to 32 retained meshes with a 64 MiB staging reservation and polls every outstanding copy with nonblocking D3D maps. Submission and completed-mesh analysis each use a 2 ms CPU slice, checked between meshes; one mesh can exceed its slice. The reservation includes both buffers and a worst-case automatic mask for each job; buffers larger than 16 MiB are rejected. Blocked material generation does not prevent independent geometry from being queued, while the one-new-material-per-frame limit remains shared with interior mask preparation. Completed exterior analysis feeds detail discovery before correspondence can be published. Authored aperture profiles or a generated-mask readback identify glass-bearing triangles before welding UV seams and separating disconnected/corner-facing surfaces. Initial correspondence waits for all current meshes. `FacadeMapping` groups nearby coplanar glass islands into physical openings while retaining original surface membership. Single-linkage sill clustering identifies levels; the entrance selects level zero without normalizing against the tallest captured window. Interior winding is room-facing, exterior winding outdoor-facing, so signed normals provide portal orientation for both courtyard and outer walls. Rows group compatible coplanar openings; disjoint adjacent stepped segments may form a chain. Log-polar shape-context descriptors include relative wall orientation, use chi-squared costs and feed Hungarian row assignment. Same-level and compatible-facing checks are hard constraints. Needleman-Wunsch alignment pairs windows monotonically within each row, with gaps for missing counterparts. Facade spans are shared across storeys; fuller cofacial rows constrain partial-row identity, and matched enclosing transverse walls anchor sparse side rows. Building-normalized position supplements shape-context costs. `RefineEntranceWindows` establishes a doorway-local fit from at least two real opening pairs on a nearby row, at aperture-derived scale. It reserves supported same-facing/same-storey local correspondences before the remaining global assignment, preserving the original descriptors and spans for distant coplanar segments. Opening assembly can join a tapered arch cap to its assembled body across broad leading. Paired portals use actual opening centres and aperture scale; unmatched windows interpolate/extrapolate along their selected row, or receive an explicitly estimated box view if no compatible row exists. The former outer-plane rejection, radial facing and global axis reflections are removed. The cache refreshes pane SRVs, removes unused inputs and recomputes on changed geometry, bounds, entrance or snapshot. All eligible captured meshes and surfaces feed placement, regardless of the player's position or the pane render limit. The renderer applies `PaneRange` after placement. `MaxPanes=0`, the default, retains all in-view glass surfaces, including the split pieces of ornate windows. An explicit positive `MaxPanes` budget prioritizes the nearest surfaces and can leave other visible windows opaque. Staging caps at 16 MiB per buffer plus an optional 1024-edge mask.

Shadow batches build a spare map in the common entrance coordinate system. Each visible pane has a fixed portal that aligns the opening centers, facade yaw, and uniform scale. The camera's full motion carries through that portal. A separate plane at the measured exterior window face plus clearance clips scenery and precipitation on the room side. Sky, billboards, weather, and shadow sampling use the same exterior transform. Each view uses its own window scissor and cropped culling frustum. The renderer reuses targets across the sky, scenery, weather, and glass passes. It clears read bindings before reusing those resources as targets. `PipelineStateGuard` releases temporary bindings and restores the host context on every exit path.

Budgeting charges each retained GPU resource once, including aliased material views. Each draw's copied animation and billboard data is charged separately. Exterior shell discovery adds window draws before retention. Enabled large static references are visited before smaller references, including culled roots and multi-bound branches. Hidden meshes and inactive switch branches are skipped. After the skyline reservation, capture retains window analysis inputs and terrain, then gives each supported structure a chance to retain a broad opaque draw before adding structural detail, clutter and remaining LOD. The remaining budget pays for scenery normal maps, with local draws first.

Material capture rejects heat-distortion surfaces and effect materials requiring angle-falloff or soft-depth fades. Their missing passes would expose unfaded effect sheets through windows. Exclusion uses authored material type/flags before texture retention and reports a separate effect-fade count. Supported flame materials retain their existing animation; weather-record sprites use the separate precipitation pass.

The exterior capture retains the loaded water system's surfaces and the water LOD tree. The compositor shades water after the solid terrain and before transparent scenery. It copies the opaque depth within the window's scissor so water can read the shoreline depth while writing its own nearest surface into the exterior depth buffer. Water normal layers retain their texture resources and advance from the captured phase on the pause-aware animation clock.

Scenery motion capture samples private clones of active NIF transform and path interpolators. The snapshot holds numeric local transforms, shared sampled tracks and skin-partition bind matrices. The renderer evaluates the hierarchy from the snapshot clock before culling and uploads the retained bone palette for weighted vertex deformation. Moving draws are excluded from the cached static shadow map.

## Verification

Build with `cmake --build build --config Release`, then run `ctest --test-dir build -C Release --output-on-failure`. The component fixture uses D3D11 WARP to exercise the production budget, binding, aperture-cache, shadow-publication and context-restoration components. The existing geometry, shader, appearance, projection, lifetime and scheduler suites remain required. These checks do not establish live Skyrim visual acceptance.

`cold_interior_initialization` measures production renderer initialization plus both lazy aperture shader creation paths, excluding WARP device creation. Run it in a fresh process with `ctest --test-dir build -C Release -R cold_interior_initialization -V` to compare first-use CPU costs. This measures shader setup, not total Skyrim loading time. `runtime_shader_compilation_regression` inspects the linked plugin's imports to reject runtime HLSL compiler calls and checks source changes and shader-compiler failure cleanup. GPU component tests exercise the embedded production shaders, while independent source-based tests retain rendering and aperture coverage checks.

The repository's `.clang-format` defines the formatting used for the refactored components.

## Tests and tools

C++ test entry points list named scenarios through `tests/TestSupport.h`. D3D fixtures own WARP setup and resource creation. The shader regression keeps its existing render sequence explicit, with scenarios grouped into geometry, glass and lighting files; shared rendering/readback operations belong to `ShaderFixture`. Assertions, numeric tolerances and the original regression preconditions remain in the scenarios.

JavaScript command files parse arguments and invoke exported operations only when run as the main module. `tools/lib` separates ZIP/ESP encoding, package file collection, PE and BSA parsing, LZ4 decoding, and aperture serialization/profile data. Source and mod packaging accept explicit input roots, allowing temporary fixtures to test the production workflows. Diagnostic readers share the BSA parser and close archive handles on all exit paths.

PowerShell entry points coordinate build or smoke-test steps. `Build-Utilities.ps1` centralizes native command failure handling and path resolution. `SmokeTest-Utilities.ps1` separates runtime validation, file copying/linking and profile configuration; the INI data lives in `tools/templates`. Smoke preparation still uses the same workspace targets and does not modify the original game installation.

In addition to CTest, `Build.ps1` runs `node --test tests/tools.test.mjs tests/package.test.mjs` and `pwsh -NoProfile -File tests/ScriptTests.ps1`. These checks cover the installable archive layout, deterministic ZIP creation, generated profiles, binary readers, runtime compatibility, and smoke-test archive installation. Run `node --test tests/validate-source-package.mjs` after generating the separate corresponding-source ZIP.

Exterior window-material buffers also supply up to 2,048 unmasked structural surfaces per mesh during the same readback. `WindowCircles` bounds consensus to 256 frame candidates and requires at least eight distinct outward directions around a complete drum. Warped framing uses a structural-only tolerance. Circular rooms map as units to measured frame planes or fitted circumference positions; those placements stay estimated. Completed glass evidence across all meshes takes precedence. Circular openings are excluded before ordinary row descriptors are built, preserving unrelated coplanar rooms.

Mapping diagnostics are enabled independently of material diagnostics. `WindowMapping` hashes a complete JSON snapshot and writes a cell-named file beside the SKSE log only when data changes. It includes raw source metadata, the entrance/host transforms, both sill/row hierarchies, circular frame inputs, candidate shell bounds, selected owners, numeric ownership-door evidence, local entrance-fit inputs, and per-surface row, level, cost, estimate flag and portal. `tools/window-mapping-report.mjs` reports level crossings, signed-facing errors and sources outside the selected building owners without the engine. Shape-context matching follows the descriptor/assignment approach in [Belongie, Malik and Puzicha](https://www2.eecs.berkeley.edu/Research/Projects/CS/vision/shape/pami.html), adapted here to signed rows and constrained levels; no thin-plate-spline image warp is used.
