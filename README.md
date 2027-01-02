# Windowsill

Windowsill is an SKSE plugin for Skyrim Special Edition, Anniversary Edition, and Skyrim VR that lets you see outdoor scenery through supported interior windows.

It retains loaded exterior geometry before you enter a building, uses the linked entrance to identify the building and estimate window correspondence, and aligns the retained view to each discovered window facade. Moving around the room changes the view through each window, giving the scenery geometric parallax.

## Features

- Shape-context correspondence with courtyard walls, constrained storeys, connected building pieces and aperture scales, with profiled glass and automatic texture-based detection for other window materials.
- Retained scenery and shadow casters, with facade clipping and perspective that follows camera movement. Wind and cutout surfaces preserve authored sidedness to prevent opposing layers from flickering.
- Glass masks that preserve painted frames and leading, with depth checks so room objects still obscure the view.
- Current-hour weather lighting, directional ambient colors, moving sunlight and retained-scenery shadows, exterior image-space grading, fog, selected cloud layers, and precipitation using the active weather's particle textures and settings.
- Glass transmission with the original texture's color and surface variation, subtle distortion, and angle-dependent reflections.
- Palette-colored fire/effect surfaces with captured UV, opacity and intensity animation curves, camera-facing flame cards, authored alpha/additive blending, and exclusion of heat-distortion and unsupported fade-dependent surfaces from color rendering.
- Near and distant water with scrolling normal layers, shallow-water color at shorelines, view-dependent reflections and sun highlights.
- Retained animation for scenery with supported NIF transform, path, and bone controllers, including birds driven by those controllers.
- Landscape LOD normal decoding and available terrain noise detail.
- An independent reversed floating-point exterior depth range, preserving closely spaced distant surfaces and scenery beyond the room camera's far plane.
- Scene-aligned projection and room-depth sampling, with optional four-sample spatial antialiasing.
- Light-space receiver-plane shadow filtering and source-flagged decal layering, avoiding camera-dependent shadow-bias dropouts and coplanar overlay depth conflicts.
- Configurable capture budgets, material filters, and diagnostic views.

Windowsill renders through SKSE using the game's loaded architecture. Capture and rendering state live in memory, and user settings live in an INI.

For component responsibilities, dependency contracts and the scene/render workflow, see [the architecture guide](ARCHITECTURE.md).

## Requirements

- Skyrim Special Edition or Anniversary Edition, including GOG 1.6.1179, with matching SKSE64 and Address Library.
- For Skyrim VR 1.4.15, use [SKSEVR 2.0.12](https://skse.silverlock.org/) and [VR Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/58101).
- D3D11.1 support.
- The Microsoft Visual C++ x64 runtime.

Windowsill relies on SKSE, Address Library, and CommonLibSSE-NG for runtime version compatibility, addresses, and engine layouts. Windowsill checks the scene-render hook against the loaded executable before patching and composites into the main D3D11 scene before image-space effects. In VR, each eye uses its own projection and region of the game's side-by-side color and depth textures. Headset alignment, frame time, and compatibility with individual upscalers and post-processors require live verification.

## Installation

1. Drag the `Windowsill-<version>.zip` release into Mod Organizer 2's mod list.
2. Enable Windowsill in MO2's mod list. The DLL, settings, and aperture profiles install under `SKSE/Plugins`.
3. Launch Skyrim through SKSE64 on desktop or SKSEVR in VR.
4. Start outdoors, approach a building's entrance, wait at least two seconds for capture, and enter normally.

When you start indoors, go outside and re-enter to capture an exterior view. To uninstall, close Skyrim and disable Windowsill in MO2's mod list.

## Configuration

`SKSE/Plugins/Windowsill.ini` supplies startup values. The [shipped configuration](config/Windowsill.ini) documents all settings.

Every mapped pane can show scenery as soon as it enters the current eye's view. The old `MaxPanes` and `PaneRange` settings are ignored, including in existing INIs.

| Settings | Purpose |
| --- | --- |
| `Enabled` | Turn capture and rendering on or off during play |
| `CaptureRadius`, `CaptureSeconds`, `MaxDraws`, `MaxRetainedMiB` | Control exterior capture and resource budgets; `CaptureSeconds` is the delay after a completed capture |
| `DoorRadius` | Controls entrance discovery |
| `GlassOpacity`, `StainedGlassOpacity`, `GlassTransmission`, `GlassTint`, `GlassReflection`, `GlassRoughness` | Adjust the appearance of glass; stained artwork has its own opacity |
| `GlassNormalStrength`, `GlassDistortionPixels` | Adjust glass surface waviness |
| `Brightness`, `Anisotropy` | Adjust exterior brightness and texture filtering |
| `ExteriorSampleScale` | `0` selects sampling by scene texture size, `1` uses the texture size, and `2` doubles each dimension where supported |
| `LinearSceneColor` | Set to `1` if your lighting mod stores linear RGB in Skyrim's main scene buffer |
| `IncludeTextures`, `ExcludeTextures` | Filter candidate window materials |
| `AutoApertures` | `1`: detect unprofiled windows; `2`: also regenerate general profiles from textures; `0`: profiles only |
| `LegacyTextureMask`, `LeadCutoff` | Enable and tune the legacy brightness-based mask when auto apertures are off |
| `YawCorrectionDegrees`, `InteriorScale` | Calibrate entrance orientation and fallback scale; paired apertures set their own scale |
| `DepthTolerance` | Adjust the depth comparison used when composing glass |
| `MappingDiagnostics` | Save numeric correspondence snapshots beside the SKSE log (default enabled) |
| `Diagnostics`, `DebugView` | Inspect materials and rendering |

### Change settings in game

With a compatible framework loaded, open its Mod Control Panel and select **Windowsill**. The **Glass**, **Rendering**, **Capture**, **Discovery**, and **Diagnostics** pages apply edits during play. Close the panel to see the result, or use **Options → Resume Game** if your framework version offers it. Capture limits and exterior discovery take effect on the next outdoor capture. Press Enter to apply a comma-separated texture filter. [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352)

Hover over a control for details. Sliders show units where applicable, and numeric mode options appear directly above their sliders.

For performance comparisons, toggle **Enabled** at the top of **Rendering**, then close the panel and compare the same view. Turning it off stops exterior capture, pane discovery, and window rendering. The completed exterior snapshot stays in memory so you can turn it back on indoors without restarting. If you enabled Windowsill before any exterior capture, go outdoors and return first. The menu and runtime hooks stay loaded while disabled; this compares active work rather than a fully unloaded DLL. Leave the change unsaved for a temporary test, or use **Save settings** to keep it after restarting.

Select **Save settings** on any Windowsill page to save all pending edits. Skyrim reads `SKSE/Plugins/Windowsill.user.ini` over `Windowsill.ini` on startup. To change an overridden value outside the game, edit or remove its entry in `Windowsill.user.ini` before launching Skyrim.

Select **Reset to saved values** on the **Rendering**, **Capture**, **Discovery**, or **Diagnostics** page to discard that page's pending edits. Other pages keep their pending edits. On the **Glass** page, **Compare with saved glass values** switches the rendered appearance between your edits and the last saved values. **Reset to saved glass values** discards the pending glass edits.

Skyrim's console also supports all eight controls. Use `setgs fWindowsillGlassOpacity 0.7`, then close the console to see the new appearance. Use `getgs fWindowsillGlassOpacity` to read the edited value.

| INI key | Console setting | Range |
| --- | --- | --- |
| `GlassTint` | `fWindowsillGlassTint` | 0–1 |
| `GlassOpacity` | `fWindowsillGlassOpacity` | 0–1 |
| `StainedGlassOpacity` | `fWindowsillStainedGlassOpacity` | 0–1 |
| `GlassTransmission` | `fWindowsillGlassTransmission` | 0.5–1 |
| `GlassReflection` | `fWindowsillGlassReflection` | 0–1 |
| `GlassRoughness` | `fWindowsillGlassRoughness` | 0–1 |
| `GlassNormalStrength` | `fWindowsillGlassNormalStrength` | 0–1 |
| `GlassDistortionPixels` | `fWindowsillGlassDistortionPixels` | 0–3 |

Run `setgs iWindowsillGlassCompare 1` to see the saved glass values and `setgs iWindowsillGlassCompare 0` to see your edits again. Use **Save settings** to keep console edits after restarting Skyrim.

Logs are written to `Windowsill.log` in SKSE's log directory. If a window stays unchanged, check the `Window alignment` matched/interior/exterior counts and shell ID, texture discovery filters, aperture diagnostics, missing exterior capture or weather data, and shader initialization errors. `DebugView` selects normal rendering (`0`), aperture coverage (`1`), transformed UVs (`2`), or the exterior before glass shading (`3`).

The startup log includes a source build fingerprint and the loaded module path. Normal packages default to `PerformanceProfiling=0`. The separate `Windowsill-1.1.1-profiling.zip` enables `PerformanceProfiling=1` in its packaged INI and includes `Docs/Windowsill/profiling-build.json` with that source fingerprint and the exact DLL SHA-256. Profiling changes observations only; it preserves the current capture policy.

To reproduce an outdoor spike:

1. Install the profiling archive through the same mod-manager entry used for the current plugin, preserving your customized INI and user overrides. If you keep an existing INI, add `PerformanceProfiling=1` under `[Windowsill]`. Then restart Skyrim. Check the build fingerprint and the profiling output path in `Windowsill.log`.
2. Load an exterior save and stand still for two minutes. Then repeat the problematic outdoor route for three minutes, crossing the same exterior cell boundaries. Keep the same graphics settings and frame cap for comparisons. Record cold entry separately from the warmed-up route.
3. Open a pause menu and wait at least two seconds for the background exporter to flush before exiting. Keep the newest `Windowsill-profile-*.jsonl` beside `Windowsill.log` and the package's `profiling-build.json`.
4. From the project folder run `node tools/profile-capture-report.mjs "<trace.jsonl>" --manifest "<profiling-build.json>"`. Use `--json` for detailed slow spans and `--from` / `--to` to select elapsed session seconds. The source fingerprint must match the installed profiling archive.

The recorder uses a fixed queue, aggregates fast calls, and exports detailed operations taking at least 0.25 ms. Producer contention drops observations and reports the loss instead of waiting for disk I/O. Output is capped at 128 MiB per process. Recording pauses during menus/loading and resumes in a new segment; ordinary outdoor grid transitions remain observable. The report measures complete plugin callbacks and world-to-post-processing callback intervals. These intervals are **not DXGI Present timings or GPU execution measurements**. Inclusive phase times overlap and must not be added together. The report exposes dropped records, capped output, and interrupted final lines. A paused exporter status is the recommended stopping point.

Profiler fixtures verify elapsed API and destruction costs, zero producer allocations, bounded concurrent publication, paused/disabled paths, and writer failure/limits. Their microbenchmark measures the recorder itself; it does not establish in-game overhead or prove that a frame spike is fixed. For system-wide blocking or unexplained world-frame gaps, correlate the trace with CPU call-stack/frame-presentation capture before changing behavior. Set `PerformanceProfiling=0` and restart to disable timing collection.


Window correspondence groups nearby coplanar glass pieces into physical openings and clusters sill heights into levels relative to the entrance. It combines signed wall geometry, building position and evidence from fuller storeys to match facades with Hungarian assignment. Candidate rows must have the same level and compatible facing. Ordered sequence alignment uses spans shared across storeys and enclosing transverse walls, allowing missing windows without stretching a partial room row across another wing. Courtyard walls are retained; facing comes from authored interior room-facing and exterior outdoor-facing winding. Each paired view maps to the actual exterior opening at a uniform scale that fits its aperture.

Nearby openings that may share a room are checked together across rows, corners, and heights. When initial placements separate those windows or reverse their order, nearby measured openings can support a shared horizontal and vertical fit. This preserves lateral order and relative heights, and gives missing counterparts estimates that follow the rest of the group. Two faces of a thin opening share one exterior anchor. Curved facades use an ordered angular fit, including partial arcs and measured exterior glazing. Mapping snapshots record which method produced each placement.

Circular rooms and complete exterior drums can be recognized from framing on discovered window materials. When glass faces are absent, their views follow measured frame centres and the fitted circumference. These placements remain explicit facade estimates.

Entrance-adjacent views use a local fit supported by actual opening pairs, retaining separate facade choices for distant parts of the same interior wall. Nearby buildings with entrances into other interiors are excluded from the connected host even when their bounds overlap. Decorated arch caps and bodies share one portal.

Rooms with a direct exterior door use that entrance first. For rooms reached through interior doors, Windowsill records both sides of each doorway as it scans the preceding room. It carries the building bounds and orientation through those doors, applying the exterior scale and yaw correction once. These links last until you return outdoors or reset the game session. A single row of similar windows cannot reverse the door-relative view. A unique match across multiple rows can correct a reversed doorway.

When two doors face each other across a passage, Windowsill checks the order of their linked positions on both sides. This catches a reversed entrance rotation even when the passage widths differ. For an estimated ground-floor window, the measured height above the doorway takes precedence if a deep basement would otherwise shift the opening toward the roof.

After placement, Windowsill checks the opening for nearby wall faces, angled trim and overlapping glass layers. It clips those obstructions from the view. If the wall faces inward and the captured building has usable bounds, Windowsill estimates a view at the outward edge of those bounds.

Building discovery includes substantially overlapping connected shell pieces, such as Dragonsreach's entrance and main hall, and combines their oriented bounds. Mere box contact does not join neighboring buildings. Windows without counterparts receive distinct fitted facade views; shell-box faces cover walls without exterior glass. The legacy `WindowMatchDistance` and `WindowAnchorDistance` INI keys are ignored.

Exterior window discovery includes camera/occlusion-culled surfaces. Capture retains the window and facade inputs used for placement before allocating the rest of the scenery budget. Placement-only walls and trim share mesh buffers with rendered scenery and need no material textures. If the budget omits a room's captured placement inputs, the original glass stays visible. Aperture coverage excludes opaque trim, and disconnected or differently oriented parts of a combined mesh are analyzed separately. Geometry and optional generated masks are read back asynchronously. The full room assignment runs on a background worker; the original glass stays visible until the current room's assignment is ready. Logs distinguish paired surfaces, facade estimates and missing facade data, and report connected shell counts. `MappingDiagnostics=1` is the default: `Windowsill-mapping-<cell>.json` beside `Windowsill.log` records raw positions/normals, models/shapes/owners, entrance/host transforms, sill levels, rows, costs and placements. Mapping JSON is rebuilt only when placement changes or diagnostics are requested, and file writes run in the background. Identical data is not rewritten. `Diagnostics=1` additionally logs individual placements and detailed scenery draw information. No cell/reference edits are required.

Matching uses loaded geometry. Repeated symmetric wall rows, different storey structures, partial discovery, unusual or reversed mesh winding, disconnected building pieces, inaccurate host selection and multiple painted windows on one surface can remain ambiguous. The shell-box fallback approximates the building envelope, including its record-bound margin. The alignment pass supports upright, approximately vertical window surfaces. Windows without a compatible exterior opening can use an estimated facade view or the entrance transform.

The renderer culls offscreen panes per eye and starts the glass fade when mapping finishes, even for panes outside the current view. Nearby panes with the same exterior transform and facade clip plane share a scenery pass. The renderer clips work to the projected glass, queries a spatial index of captured scenery, and shares completed shadow maps. Frame time in Skyrim still needs measurement.

Windows can retain their original appearance while a room loads or if the exterior snapshot, linked entrance, weather or placement geometry is unavailable. Texture exclusions, empty aperture profiles, unsupported meshes and game-depth occlusion can also leave original pixels visible.

`GlassOpacity=0.35` retains 35% of the game's original rendered glass over the exterior, preserving its texture, colored decoration, glow and material shading even against dark scenery. Opaque frames and leading stay original. `0` fully replaces the glass; `1` keeps its original opaque appearance.

`StainedGlassOpacity=0.75` independently retains 75% of stained-glass artwork by default. A cached GPU palette analysis identifies substantial regions of distinct pigments in the loaded diffuse texture, using an automatic or manual aperture to exclude framing when available. Neutral and uniformly tinted panes use `GlassOpacity`. Classification follows texture replacements and exposed streaming mips, without filename or building exceptions, and also runs for estimated openings. Very muted or monochromatic artwork can be missed by this heuristic. Both opacity controls support the menu's preview, comparison, reset, and Save settings.

`GlassTint=0.65` additionally filters the exterior with the source texture's color. Its range is `0` (no filter) to `1` (full source-color filtering). `GlassTransmission` controls transmitted brightness independently of the retained glass layer. Texture alpha remains a material mask; detected or profiled apertures define where glass can transmit.

`MaxRetainedMiB` limits the retained scenery resources. Capture preserves visible object LOD segments and the selected mesh LOD range. The defaults retain up to 1,536 MiB and 12,000 draws within 30,000 units for local geometry. Capture budgets structure meshes and grouped distant object LOD together so a roof or other fragment stays with its base. Attached windows, linked doors, and trim are eligible when their captured support surfaces fit. Under memory pressure, capture can use smaller diffuse textures and simpler terrain materials. Coarse terrain stays at its original height where the detailed ground was dropped. While outdoors, capture estimates sight lines through all detected windows of the nearest entrance’s building. It favors surface detail straight ahead of those windows, then at wider angles. This estimate never culls objects or changes when the camera turns indoors. When buildings need smaller textures, capture spends up to one eighth of the scenery budget on the entrance building and surfaces close to its windows. A further 1/64 can improve visible walls before optional objects are selected. Unused space remains available for other scenery. When full normal maps do not fit, capture tries smaller authored mip levels before falling back to geometric normals. `Diagnostics=1` logs enabled structure references whose main surfaces are absent from the snapshot used for the room.

To inspect a saved snapshot from a source checkout, run `node tools/window-mapping-report.mjs <path-to-JSON>`. The report lists floor crossings, facing errors and the chosen sources. Snapshots contain numeric geometry summaries, not game meshes or texture pixels.

The [offline Placement Editor](tools/placement-editor/README.md) displays both sides of a mapping capture and records expected opening and wall placements for replay validation. Launch it from the source checkout with `tools/Start-PlacementEditor.cmd`.

## Exterior lighting

The geometry stays captured, but its lighting is evaluated from the current game clock on every scene update, including after waiting or sleeping indoors. The exterior climate and current/outgoing weather supply the time-of-day colors, six directional ambient colors, fog, and image-space sunlight scale, additive sky scale, saturation, brightness, tint, contrast and Reinhard white coefficient. Indoor ambient light only supplies the fallback glass reflection. `Brightness=1.0` is the neutral default; an existing customized INI can retain its previous multiplier.

The sun orbit starts at the observed outdoor sun position and advances through the retained climate's day/night cycle. The sky uses separate horizon, lower-sky and upper-sky colors and hides the solar disc below the horizon. Nighttime directional illumination uses the weather's night colors and an approximate above-horizon path. Cached 4096-square shadow maps relight retained static geometry as the direction changes, including after time skips. Completed shadow maps blend on every presented frame over the measured update interval, avoiding the visible once-per-second shadow jumps. Bilinear comparison filtering and receiver-slope depth correction reduce shimmer on buildings. Alpha-tested surfaces preserve transparent holes.

Shadow work runs in batches of at most 128 indexed submissions or 2 ms of CPU submission time per frame; this is not a GPU timing guarantee. Two completed maps remain available during interpolation while a third map builds. The three maps add 192 MiB beyond retained resource and screen-target memory; their casters and coverage are limited to captured scenery. Interpolation can briefly soften moving shadow edges and follows completed captures with a small delay. Large time skips discard an obsolete in-progress map and rebuild from the new clock.

Live engine weather changes take precedence. If an in-progress weather blend freezes indoors, Windowsill completes that blend using its last observed rate, or a one-game-hour full-transition fallback when no rate was observed. It does not select later random weather, update global Sky state, or load exterior gameplay cells. The palette continues to change with time even if the engine stops updating outdoor colors.

This is an exterior lighting simulation. Image-space grading uses a fixed outdoor contrast pivot; view-dependent eye adaptation, bloom and renderer-specific postprocessing are not copied from the room or reproduced exactly.

Precipitation uses perspective-sized sprites from the current/outgoing weather's particle texture, including texture replacers. Particle sizes, gravity, rotation, atlas layout, volume, density and transition thresholds come from the weather's shader-particle record. Exterior emitter wind is retained when available. Particles render behind the window and respect retained scenery depth, then receive the same glass and exterior grading as the view. Invalid or missing particle resources omit that layer. Particle placement, density conversion, rain streaking and shelter occlusion remain approximations; Skyrim's outdoor particle pass is not replayed.

Fire materials preserve active float-controller curves for UV offsets/scales, opacity and emission intensity. They advance every presented frame, retain their capture phase and loop mode, and pause with the game. Numeric curve samples are retained without keeping exterior controller targets alive. Authored transforms beneath rotate-about-up and face-center billboard nodes orient flame cards toward the mapped indoor camera every frame while preserving their authored up axis, placement and child offsets. Other billboard modes keep their captured pose. Particle emitters and unsupported controller types remain static or are omitted.

## Window profiles

All discovered window materials can now receive an aperture without hand-drawn polygons. `AutoApertures=1` generates a texture-space mask for materials without a matching profile, using spatially averaged authored colors and normal-map evidence, sustained dark/beveled lines, and atlas padding. Paired bevels protect bright flat metal centers as well as bar edges. Fine glass mottling and isolated stains no longer produce fractional or opaque speckles in pane interiors. Generated masks use full glass/structure coverage; sampling still smooths their boundaries. A GPU cleanup closes enclosed disconnected clear patches of at most 64 mask texels, preserving larger connected openings and openings touching a texture border. Manual profiles are unaffected. Masks use the game's loaded resources, including texture replacers and exposed streaming mips. Composition generates at most one new mask per frame with a 1024-pixel longest edge, then reuses it with the material's UV transforms and wrap/clamp settings. During window matching, the current mesh can additionally generate one temporary analysis mask. The renderer uses these masks for glass composition and precipitation coverage. When automatic detection finds no usable glass on a retained upright window piece, Windowsill estimates an aperture from that piece, insetting each edge by one eighth of its size. The original window remains visible while initial analysis is pending.

The detector is heuristic: arbitrary textures do not encode a universal glass label. Neutral panes are the strongest case; smooth colored glass can be recognized with normal-map evidence. Ornate stained glass, gray stone/metal, unusual normal maps, low-resolution assets, and severely changed atlases can confuse detection. Inspect `DebugView=1` and use a precise override or exclusion where needed. Universal coverage and correct trim on every modded window are not established.

Automatic detection looks for `_em.dds` environment masks, `_g.dds` glow maps, and `_m.dds` material masks through Skyrim's resource system. It checks whether the maps agree with the diffuse before using them to find glass. If a glow map has a different fine pattern but highlights the same material, diffuse color and normal detail determine the pane boundaries. Aligned material masks can locate the glass when stronger evidence is unavailable. The diffuse then resolves narrow lead strips that the material mask blurs. The detector falls back to local diffuse and normal rules when needed. Unprofiled glow and mask textures are excluded from window discovery even when a mesh uses one as its diffuse texture.

[Windowsill.apertures](config/Windowsill.apertures) ships precise masks for verified vanilla diffuse textures. A mask applies when `DiffuseSHA256` matches the DDS that Skyrim resolves, including when an identical DDS is renamed. A texture replacer with different bytes uses automatic detection if it passes the window texture filters and `AutoApertures` is enabled. `AutoApertures=2` also regenerates matching general masks with glass coverage. Matching model/shape-specific profiles and empty masks take precedence. `AutoApertures=0` uses matching authored profiles, with the legacy brightness heuristic available separately.

To migrate an older custom profile, add `DiffuseSHA256` from the exact DDS used to author it. The [Aperture Editor](tools/aperture-editor/README.md) writes this hash when saving. Profiles without a hash are kept in the file and skipped in game.

Automatic detection accepts smooth tinted panes across the full saturation range. Warm textured panes can qualify through small normal variations in both tangent directions, measured over a nine-texel footprint; flat wooden backing and directional strip bevels remain structural. Wider color and brightness context protects broad dark metal beyond the local bevel search. Distant contrast requires a pigment change or deeply dark material, preserving ordinary shading within a pane. These are general material heuristics, not guaranteed semantic glass identification. Existing manual profiles can still be useful for ambiguous materials.

An exact profile identifies a window regardless of its texture name; `IncludeTextures` discovers other candidates (default `window`). `ExcludeTextures` overrides both paths. The default no longer excludes stained, temple, or palace windows. Existing customized INIs retain their own filters. The same discovery rules identify exterior host shells and interior panes.

Profiles match exact diffuse texture paths and can restrict a match to a model and shape. Paths are case insensitive and accept either slash style. Place specific overrides before general profiles.

Exterior building identification is independent of camera and occlusion culling when looking for window materials. Entrance matching prefers the building's rotated reference bounds over nearby bounding-sphere centers, including when recovering a door link after entering.

```ini
[textures/example/customwindow.dds]
Size=1024
Model=architecture/example/customwindow.nif
Shape=GlassSurface
Polygon=32,32 480,32 480,992 32,992
Polygon=544,32 992,32 992,992 544,992
```

Coordinates use the declared square reference UV space. Declare `Size` before polygons; multiple `Polygon` entries combine their glass regions. Use `GlassOnly=1` only for verified geometry containing glass alone. Invalid profiles are rejected and logged.

Manual profiles assume their authored UV layout. With `AutoApertures=1`, Windowsill uses the shipped vanilla profiles and detects windows without a profile. Use `AutoApertures=2` to detect a replacer with a different UV layout. Model- and shape-specific profiles and explicit empty masks retain precedence.

The [offline Aperture Editor](tools/aperture-editor/README.md) opens the shipped profiles on your local game textures and saves hand-painted corrections. Build `WindowsillTextureTool`, then run `tools/Start-ApertureEditor.cmd` from the source checkout. The editor runs separately from Skyrim.

## Limitations

- Exterior geometry is captured outdoors and replayed indoors. Capture excludes actors and grass. The renderer approximates terrain blending and caches shadows from stationary scenery.
- Sky, nocturnal light direction, weather effects, and reflections are approximations. Frozen in-progress weather blends can finish locally; subsequent random weather selection still depends on the engine. Live exterior/interior comparisons remain unverified.
- The compositor follows the world pass's projection jitter and render viewport. Temporal effects use Skyrim's existing glass depth and motion vectors, so the reconstructed exterior can show temporal artifacts during movement. Automatic sampling uses four spatial samples per pixel up to a 2,073,600-pixel scene color allocation. At 3440×1440, explicitly doubling the exterior dimensions adds about 170 MiB to the color and depth targets.
- Window-centered matching compensates for floorplan offsets. Correspondence and host identification remain heuristic, so some layouts can still pair incorrectly or retain the original glass. Inaccurate facade estimates can place the virtual eye at the wrong exterior position.
- Rotate-about-up and face-center billboards follow the mapped camera. Retained motion covers standalone transform controllers and the strongest active transform sequence per node. Scripted state changes, sequence blending, particle emitters, and unsupported deformation systems require the live scene. Heat-haze distortion volumes and effects that depend on angle or soft-depth fades are omitted.
- Water uses a separate retained-scene pass with exterior sky colors or a loaded material cubemap for reflections. The earlier render hook supplies engine post-processing, but native water requires live exterior camera and render targets. Water surface displacement, flow maps, and refraction are unsupported. Surfaces without an associated water record animate at one quarter of the original fallback current speed.
- Special glass shaders and complex PBR materials are unsupported. Captured resource quality and configured budgets limit visible detail.
- Rendering adds GPU and memory costs. Performance has not been measured across representative setups.

## Building from source

Use Windows with Visual Studio's Desktop development with C++ workload, a Windows SDK, CMake, and Node.js. Exact compiler and language requirements are declared in [CMakeLists.txt](CMakeLists.txt).

Provide a [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) source checkout at `external/CommonLibSSE-NG`, with its OpenVR submodule initialized, and a compatible installed dependency tree containing fmt, spdlog, DirectXTK, and the rapidcsv header. [THIRD_PARTY.md](THIRD_PARTY.md) records the dependency revisions used by this project. Dependencies and local build outputs are excluded from Git.

For a Git checkout, run `git -C external/CommonLibSSE-NG submodule update --init extern/openvr` to prepare the OpenVR SDK. The corresponding-source ZIP already includes the required SDK files.

Configure, compile, and run the native checks:

```powershell
cmake -S . -B build -A x64 -DCOMMONLIB_SOURCE=./external/CommonLibSSE-NG -DDEPENDENCIES_ROOT=./build/dependencies/install
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

The DLL and release debug symbols are written to `build/bin/Release`. Keep the matching PDB when investigating a crash. Tests cover plugin resource lifetime, environment interpolation, aperture parsing and rasterization, geometry selection, scheduling, portal mapping, and software-rendered Direct3D shader behavior.

The build compiles and embeds all runtime shaders in the DLL. Entering an interior loads this optimized bytecode directly, avoiding first-use HLSL compilation stalls. Shader source changes automatically rebuild the bytecode; no extra shader files or runtime cache need to be installed.

Exterior capture and interior pane discovery run in cooperative 2 ms CPU slices on the game thread, preserving the previous complete data during refresh. Unchanged panes reuse their captured draws and texture views. Replaced scenery and cancelled capture collections share a 0.5 ms cleanup budget, releasing retained owners one entry at a time on the game thread. Cleanup continues while capture is disabled, paused, or loading, without resuming cancelled scene reads. Interrupted captures cannot publish after a cell or settings change. An individual engine operation or mesh conversion can exceed a slice; live frame-time acceptance still requires an in-game trace.

Interior geometry analysis submits up to 32 independent readbacks at once, within a 64 MiB staging reservation, and polls them without waiting for the GPU. This removes the former one-mesh-per-frame delay before windows become transparent. Window placement still uses the complete room and facade inputs. The component regression measures simulated world frames for an interior with 130 supported meshes; total in-game entry time also depends on scene discovery, material analysis and GPU completion.

Build, validate, and package the installable ZIP in `dist` with [Build.ps1](Build.ps1). The installed dependency tree supplies the license notices for the archive.

```powershell
./Build.ps1 -DependenciesRoot ./build/dependencies/install
```

When publishing the mod, generate and offer the corresponding-source ZIP alongside the installable ZIP. Use the CommonLib checkout and dependency tree that built the DLL. If the upstream archives and port files are in vcpkg, pass the downloads directory and vcpkg root as the final two arguments to [source-package.mjs](tools/source-package.mjs). [THIRD_PARTY.md](THIRD_PARTY.md) lists the source inputs.

```powershell
node tools/source-package.mjs ./external/CommonLibSSE-NG ./build/dependencies/install
node --test tests/validate-source-package.mjs
```

## License

Windowsill's own source is [MIT licensed](LICENSE). The combined DLL links CommonLibSSE-NG and is distributed under GPL terms with upstream exceptions. See [THIRD_PARTY.md](THIRD_PARTY.md) and [licenses](licenses) for dependency notices and corresponding-source requirements.

No Skyrim meshes, textures, masters, archives, or executables are included in the repository. Local game inspection inputs and outputs remain excluded.
