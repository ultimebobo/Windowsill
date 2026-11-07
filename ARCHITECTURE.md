# Scene capture and rendering

`Scene.cpp` coordinates game-thread updates. `Renderer.cpp` checks whether presentation is allowed and delegates to the render pipeline. Both accept their dependencies explicitly; `Get()` wires the production instances together and keeps their engine/GPU resources alive until process exit, as required by `ProcessLifetime.h`.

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
| `src/rendering/` | D3D resources, presentation hooks, shaders, render passes and retained textures |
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
| `PresentationHooks` | DXGI hook chaining and duplicate-presentation prevention |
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

Frames carry the primary entrance shell plus substantially overlapping connected owners (up to 16), combined oriented bounds and the exterior entrance position. `HostGeometry` tests box axes with a 32-unit overlap requirement; mere contact is insufficient. Window discovery and opaque reveal eligibility use the same owner set, including separate entrance/main-hall pieces. `DiscoverShells` collects numeric `buildingEntrances` over the full shell-discovery radius, separately from transition-door resolution. Connectivity stops at a shell independently entered into another interior unless it also has an entrance into the current interior. This boundary prevents overlap chains from merging neighboring houses while retaining unclaimed wings and towers.

Automatic aperture masks use texture-resource identity plus view format, exposed mip range and sRGB interpretation, including the optional normal map. Independent retained SRVs from different shapes or periodic discovery share the same mask; actual resource/view changes require a new one. Generation remains bounded to one new material per presentation. Entry planes describe verified geometric openings independently of room occlusion. Mapped exterior and weather use those openings and private exterior depth; only final glass composition tests room visibility. Each of the surrounding four game-depth texels is compared with the pane plane at that texel's jittered centre, using screen-space depth derivatives. Bilinear weights then reconstruct visibility coverage, without interpolating depths or widening their tolerance. Solid foreground remains occluded; mixed border pixels receive fractional coverage. The standalone scene path retains room-depth clipping when geometric entry-plane mode is disabled.

Render order is explicit in `RenderPipeline::Render`. `WindowMapping` stages one retained mesh at a time and polls with nonblocking D3D maps. Authored aperture profiles or a generated-mask readback identify glass-bearing triangles before welding UV seams and separating disconnected/corner-facing surfaces. Initial correspondence waits for all current meshes. `FacadeMapping` groups nearby coplanar glass islands into physical openings while retaining original surface membership. Single-linkage sill clustering identifies levels; the entrance selects level zero without normalizing against the tallest captured window. Interior winding is room-facing, exterior winding outdoor-facing, so signed normals provide portal orientation for both courtyard and outer walls. Rows group compatible coplanar openings; disjoint adjacent stepped segments may form a chain. Log-polar shape-context descriptors include relative wall orientation, use chi-squared costs and feed Hungarian row assignment. Same-level and compatible-facing checks are hard constraints. Needleman-Wunsch alignment pairs windows monotonically within each row, with gaps for missing counterparts. Facade spans are shared across storeys; fuller cofacial rows constrain partial-row identity, and matched enclosing transverse walls anchor sparse side rows. Building-normalized position supplements shape-context costs. `RefineEntranceWindows` establishes a doorway-local fit from at least two real opening pairs on a nearby row, at aperture-derived scale. It reserves supported same-facing/same-storey local correspondences before the remaining global assignment, preserving the original descriptors and spans for distant coplanar segments. Opening assembly can join a tapered arch cap to its assembled body across broad leading. Paired portals use actual opening centres and aperture scale; unmatched windows interpolate/extrapolate along their selected row, or receive an explicitly estimated box view if no compatible row exists. The former outer-plane rejection, radial facing and global axis reflections are removed. The cache refreshes pane SRVs, removes unused inputs and recomputes on changed geometry, bounds, entrance or snapshot. It caps at 512 meshes and 256 surfaces per side; staging caps at 16 MiB per buffer plus an optional 1024-edge mask.

Shadow batches build a spare map in the common entrance coordinate system without exposing incomplete results. Each visible matched window then gets its own entry-plane, reveal-atlas, sky, scenery, weather and glass sequence. Its portal aligns actual opening centers and facade yaw while preserving the configured uniform scale. Sky, light direction, directional ambient, host bounds, billboard eyes and weather use that portal; completed current/previous shadow matrices are remapped into it. Each view uses its own window scissor and cropped culling frustum. Opaque shell reveals use a separate 1024-square R8 atlas in fixed window-plane coordinates, avoiding camera-pixel quantization and perspective footprint intersections in the cut. Mapping supplies the plane and orthographic projection; the atlas rasterizes the split pane's actual triangles and aperture coverage. The 1 MiB atlas is reused across windows, alongside the screen-space entry planes used for scenery entry and weather. Targets are reused and composition happens before the next window overwrites them; read bindings are cleared before reusing those resources as targets. `PipelineStateGuard` releases temporary bindings and restores the host context on every exit path.

Budgeting charges each retained GPU resource once, including aliased material views. Each draw's copied animation and billboard data is charged separately. Exterior shell discovery adds window draws before retention. Enabled large static references are visited before smaller references, including culled roots and multi-bound branches. Hidden meshes and inactive switch branches are skipped. After the skyline reservation, capture retains window analysis inputs and terrain, then gives each supported structure a chance to retain a broad opaque draw before adding structural detail, clutter and remaining LOD. The remaining budget pays for scenery normal maps, with local draws first.

Material capture rejects heat-distortion surfaces and effect materials requiring angle-falloff or soft-depth fades. Their missing passes would expose unfaded effect sheets through windows. Exclusion uses authored material type/flags before texture retention and reports a separate effect-fade count. Supported flame materials retain their existing animation; weather-record sprites use the separate precipitation pass.

## Verification

Build with `cmake --build build --config Release`, then run `ctest --test-dir build -C Release --output-on-failure`. The component fixture uses D3D11 WARP to exercise the production budget, binding, aperture-cache, shadow-publication and context-restoration components. The existing geometry, shader, appearance, projection, lifetime and scheduler suites remain required. These checks do not establish live Skyrim visual acceptance.

The repository's `.clang-format` defines the formatting used for the refactored components.

## Tests and tools

C++ test entry points list named scenarios through `tests/TestSupport.h`. D3D fixtures own WARP setup and resource creation. The shader regression keeps its existing render sequence explicit, with scenarios grouped into geometry, glass and lighting files; shared rendering/readback operations belong to `ShaderFixture`. Assertions, numeric tolerances and the original regression preconditions remain in the scenarios.

JavaScript command files parse arguments and invoke exported operations only when run as the main module. `tools/lib` separates ZIP/ESP encoding, package file collection, PE and BSA parsing, LZ4 decoding, and aperture serialization/profile data. Source and mod packaging accept explicit input roots, allowing temporary fixtures to test the production workflows. Diagnostic readers share the BSA parser and close archive handles on all exit paths.

PowerShell entry points coordinate build or smoke-test steps. `Build-Utilities.ps1` centralizes native command failure handling and path resolution. `SmokeTest-Utilities.ps1` separates runtime validation, file copying/linking and profile configuration; the INI data lives in `tools/templates`. Smoke preparation still uses the same workspace targets and does not modify the original game installation.

In addition to CTest, run `node --test tests/tools.test.mjs tests/package.test.mjs` after generating the distributions, and `pwsh -NoProfile -File tests/ScriptTests.ps1`. The script fixtures cover deterministic archives, generated profiles, binary readers, package contents/hashes, PowerShell parsing, failed native commands, runtime compatibility checks and profile templates. `Build.ps1` runs these checks as part of its workflow.

Exterior window-material buffers also supply up to 2,048 unmasked structural surfaces per mesh during the same readback. `WindowCircles` bounds consensus to 256 frame candidates and requires at least eight distinct outward directions around a complete drum. Warped framing uses a structural-only tolerance. Circular rooms map as units to measured frame planes or fitted circumference positions; those placements stay estimated. Completed glass evidence across all meshes takes precedence. Circular openings are excluded before ordinary row descriptors are built, preserving unrelated coplanar rooms.

Mapping diagnostics are enabled independently of material diagnostics. `WindowMapping` hashes a complete JSON snapshot and writes a cell-named file beside the SKSE log only when data changes. It includes raw source metadata, the entrance/host transforms, both sill/row hierarchies, circular frame inputs, candidate shell bounds, selected owners, numeric ownership-door evidence, local entrance-fit inputs, and per-surface row, level, cost, estimate flag and portal. `tools/window-mapping-report.mjs` reports level crossings, signed-facing errors and sources outside the selected building owners without the engine. Shape-context matching follows the descriptor/assignment approach in [Belongie, Malik and Puzicha](https://www2.eecs.berkeley.edu/Research/Projects/CS/vision/shape/pami.html), adapted here to signed rows and constrained levels; no thin-plate-spline image warp is used.
