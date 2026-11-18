# Windowsill

Windowsill is an experimental SKSE plugin for Skyrim Special Edition and Anniversary Edition that lets you see outdoor scenery through supported interior windows.

Version 0.2.46 adds verified glass coverage for Riton Solitude 2K's `SWindow03`, keeps adjacent Blue Palace cupola bays separate, and limits geometry-only fallback to single-plane interior draws. Restart Skyrim and capture outside the palace again before reopening its placement capture.

Version 0.2.45 gives loaded buildings and other large statics a chance to retain their main surfaces before nearby detail fills the capture budget. Restart Skyrim and capture outdoors again after installing. The `Exterior coverage` line describes the snapshot actually used for the room.

Version 0.2.44 prioritizes diffuse-textured scenery under memory pressure, preserves highlight detail with high-gain weather settings, and defaults to native-resolution exterior targets above 1080p. Restart Skyrim and capture outdoors again after installing.

Version 0.2.43 improves automatic apertures for muted tinted glass, frosted warm glass and broad dark framing. Detection uses loaded diffuse and normal textures without location or asset-name exceptions. Existing general profiles still take precedence in mode 1: use `AutoApertures=2` to detect additional atlas regions used by custom meshes, including Birna's front windows in The Great City of Winterhold. Restart Skyrim and recapture outdoors after installing; in-game visual confirmation remains pending.

It retains loaded exterior geometry before you enter a building, uses the linked entrance to identify the building and estimate window correspondence, and aligns the retained view to each discovered window facade. Moving around the room changes the view through each window, giving the scenery geometric parallax.

## Features

- Shape-context correspondence with courtyard walls, constrained storeys, connected building pieces and aperture scales, with profiled glass and automatic texture-based detection for other window materials.
- Two-sided retained scenery and shadow casters, with facade clipping and perspective that follows camera movement.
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

Windowsill does not replace architecture or override cells, worldspaces, placed references, or navigation meshes. Its lightweight companion ESP contains only a metadata global. No Papyrus scripts or plugin save data are used.

For component responsibilities, dependency contracts and the scene/render workflow, see [the architecture guide](ARCHITECTURE.md).

**The project is experimental. Automated checks cover rendering and geometry logic, but in-game visual acceptance, performance, and broad compatibility remain unverified.** See [validation](VALIDATION.md) and the [development roadmap](IMPLEMENTATION_PLAN.md).

## Requirements

- A supported x64 Skyrim Special Edition or Anniversary Edition runtime, with matching SKSE64 and Address Library.
- D3D11.1 support.
- The Microsoft Visual C++ x64 runtime.

The plugin enforces the runtime allowlist in [Plugin.cpp](src/plugin/Plugin.cpp). Windowsill composites into Skyrim's main D3D11 scene buffer before image-space effects. Upscalers and post-processors that consume this scene receive the composite through the normal rendering pipeline. Individual ENB, ReShade, Community Shaders, HDR, frame generation, and Direct3D conversion-layer setups still need in-game verification.

## Installation

1. Drag the `Windowsill-<version>.zip` release into Mod Organizer 2's mod list.
2. Enable the mod and `Windowsill.esp`. MO2 installs the DLL, settings, and aperture profiles under `SKSE/Plugins`.
3. Launch Skyrim through SKSE.
4. Start outdoors, approach a building's entrance, wait at least two seconds for capture, and enter normally.

Starting directly indoors provides no exterior snapshot until you go outside and enter again. To uninstall, disable the mod and its ESP, then restart Skyrim.

## Configuration

`SKSE/Plugins/Windowsill.ini` supplies startup values. Changing `Enabled` requires restarting Skyrim. The [shipped configuration](config/Windowsill.ini) documents all settings.

| Settings | Purpose |
| --- | --- |
| `Enabled` | Enable or disable the plugin |
| `CaptureRadius`, `CaptureSeconds`, `MaxDraws`, `MaxRetainedMiB` | Control exterior capture and resource budgets |
| `DoorRadius` | Controls entrance discovery |
| `PaneRange`, `MaxPanes` | Limit the distance and number of panes rendered per frame; placement uses all eligible captured panes |
| `GlassOpacity`, `GlassTransmission`, `GlassTint`, `GlassReflection`, `GlassRoughness` | Adjust the appearance of glass |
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

Select **Save settings** on any Windowsill page to save all pending edits. Skyrim reads `SKSE/Plugins/Windowsill.user.ini` over `Windowsill.ini` on startup. To change an overridden value outside the game, edit or remove its entry in `Windowsill.user.ini` before launching Skyrim.

On the **Glass** page, **Compare with saved glass values** switches the rendered appearance between your edits and the last saved values. **Reset to saved glass values** discards the pending glass edits.

Skyrim's console also supports all seven controls. Use `setgs fWindowsillGlassOpacity 0.7`, then close the console to see the new appearance. Use `getgs fWindowsillGlassOpacity` to read the edited value.

| INI key | Console setting | Range |
| --- | --- | --- |
| `GlassTint` | `fWindowsillGlassTint` | 0–1 |
| `GlassOpacity` | `fWindowsillGlassOpacity` | 0–1 |
| `GlassTransmission` | `fWindowsillGlassTransmission` | 0.5–1 |
| `GlassReflection` | `fWindowsillGlassReflection` | 0–1 |
| `GlassRoughness` | `fWindowsillGlassRoughness` | 0–1 |
| `GlassNormalStrength` | `fWindowsillGlassNormalStrength` | 0–1 |
| `GlassDistortionPixels` | `fWindowsillGlassDistortionPixels` | 0–3 |

Run `setgs iWindowsillGlassCompare 1` to see the saved glass values and `setgs iWindowsillGlassCompare 0` to see your edits again. Use **Save settings** to keep console edits after restarting Skyrim.

Logs are written to `Windowsill.log` in SKSE's log directory. If a window stays unchanged, check the `Window alignment` matched/interior/exterior counts and shell ID, texture discovery filters, aperture diagnostics, missing exterior capture or weather data, and shader initialization errors. `DebugView` selects normal rendering (`0`), aperture coverage (`1`), transformed UVs (`2`), or the exterior before glass shading (`3`).

Window correspondence groups nearby coplanar glass pieces into physical openings and clusters sill heights into levels relative to the entrance. It combines signed wall geometry, building position and evidence from fuller storeys to match facades with Hungarian assignment. Candidate rows must have the same level and compatible facing. Ordered sequence alignment uses spans shared across storeys and enclosing transverse walls, allowing missing windows without stretching a partial room row across another wing. Courtyard walls are retained; facing comes from authored interior room-facing and exterior outdoor-facing winding. Each paired view maps to the actual exterior opening at a uniform scale that fits its aperture.

Nearby openings that may share a room are checked together across rows, corners, and heights. When initial placements separate those windows or reverse their order, nearby measured openings can support a shared horizontal and vertical fit. This preserves lateral order and relative heights, and gives missing counterparts estimates that follow the rest of the group. Two faces of a thin opening share one exterior anchor. Curved facades use an ordered angular fit, including partial arcs and measured exterior glazing. Mapping snapshots record which method produced each placement.

Version 0.2.33 also recognizes circular rooms and complete exterior drums from framing on discovered window materials. When glass faces are absent, their views follow measured frame centres and the fitted circumference instead of unrelated dormers or building-box faces. These placements remain explicit facade estimates. Regressions assert opening identity for partial courtyard/front/side rows and all panes around circular rooms, including production GPU readback. See [VALIDATION.md](VALIDATION.md) for the local bedroom/cupola replay and remaining live verification.

Version 0.2.34 constrains entrance-adjacent views with a local fit supported by actual opening pairs, retaining separate facade choices for distant parts of the same interior wall. Nearby buildings with entrances into other interiors are excluded from the connected host even when their bounds overlap. Decorated arch caps and bodies share one portal. Regression tests cover these cases while preserving the confirmed bedroom and cupola matches. Restart and capture outdoors again after installing to collect the new building-ownership evidence.

Building discovery includes substantially overlapping connected shell pieces, such as Dragonsreach's entrance and main hall, and combines their oriented bounds. Mere box contact does not join neighboring buildings. Windows without counterparts receive distinct fitted facade views; shell-box faces cover walls without exterior glass. The legacy `WindowMatchDistance` and `WindowAnchorDistance` INI keys are ignored.

Exterior window discovery includes camera/occlusion-culled surfaces and shares the existing retention budget. Aperture coverage excludes opaque trim, and disconnected or differently oriented parts of a combined mesh are analyzed separately. Geometry and optional generated masks are read back asynchronously, one mesh at a time; windows stay original while the initial assignment is pending. Logs distinguish paired surfaces, facade estimates and missing facade data, and report connected shell counts. `MappingDiagnostics=1` is the default: `Windowsill-mapping-<cell>.json` beside `Windowsill.log` records raw positions/normals, models/shapes/owners, entrance/host transforms, sill levels, rows, costs and placements. Identical data is not rewritten. `Diagnostics=1` additionally logs individual placements. No cell/reference edits are required.

Matching is an inference from loaded geometry, not an authored link in Skyrim's records. Repeated symmetric wall rows, different storey structures, partial discovery, unusual/reversed mesh winding, disconnected building pieces, inaccurate host selection and multiple painted windows on one surface can remain ambiguous. Shell-box fallback approximates walls from the building envelope, including its record-bound margin; it does not reconstruct concave or stepped architecture. Only upright, approximately vertical window surfaces are supported by this alignment pass. Windows without a compatible exterior opening use an estimated view. If no facade anchor is available, the view uses the entrance transform. The renderer applies PaneRange and MaxPanes after estimating the views. Each visible aligned surface adds a scenery pass; scissor rectangles and window-frustum culling bound the work, and completed shadow maps are shared. Live performance remains unmeasured.

Version 0.2.17 fixes a confirmed resource-release crash during DLL shutdown and skips capture until the destination cell is attached and agrees with the engine's active interior/exterior state. Save/load resets are serialized with scene updates. Scene, renderer, and scheduler state live until process exit, avoiding late graphics releases and worker joins under the loader lock; normal gameplay resets still release captured resources. Restart Skyrim after installing. Repeated outdoor transitions still require live verification; see [VALIDATION.md](VALIDATION.md) for the crash evidence and limits.

Version 0.2.18 adds the shared Solitude `SWindow03` glass layout used in the Blue Palace. `GlassOpacity=0.35` retains 35% of the game's original rendered glass over the exterior, preserving its texture, colored decoration, glow and material shading even against dark scenery. Opaque frames and leading stay original. `0` fully replaces the glass; `1` keeps its original opaque appearance. Existing INIs without this setting use the new default. Restart Skyrim after installing.

`GlassTint=0.65` additionally filters the exterior with the source texture's color. Its range is `0` (no filter) to `1` (full source-color filtering). `GlassTransmission` controls transmitted brightness independently of the retained glass layer. Texture alpha remains a material mask; detected or profiled apertures define where glass can transmit.

`MaxRetainedMiB` limits the retained scenery resources. Capture preserves visible object LOD segments and the selected mesh LOD range. The defaults retain up to 1,536 MiB and 12,000 draws within 30,000 units for local geometry. After the skyline reservation, window correspondence and local terrain take priority. Capture then gives each supported large static reference a chance to retain a broad opaque surface before filling in more structural surfaces and clutter. It preserves diffuse textures and keeps scenery normal maps when they fit, using geometric normals for the remaining draws. `Diagnostics=1` logs enabled structure references whose main surfaces are absent from the snapshot used for the room. Distant scenery uses the detail Skyrim has loaded.

To inspect a saved snapshot from a source checkout, run `node tools/window-mapping-report.mjs <path-to-JSON>`. The report lists floor crossings, facing errors and the chosen sources. Snapshots contain numeric geometry summaries, not game meshes or texture pixels.

The [offline Placement Editor](tools/placement-editor/README.md) displays both sides of a mapping capture and records expected opening and wall placements for replay validation. Launch it from the source checkout with `tools/Start-PlacementEditor.cmd`.

## Exterior lighting

The geometry stays captured, but its lighting is evaluated from the current game clock on every scene update, including after waiting or sleeping indoors. The exterior climate and current/outgoing weather supply the time-of-day colors, six directional ambient colors, fog, and image-space sunlight scale, additive sky scale, saturation, brightness, tint, contrast and Reinhard white coefficient. Indoor ambient light only supplies the fallback glass reflection. `Brightness=1.0` is the neutral default; an existing customized INI can retain its previous multiplier.

The sun orbit starts at the observed outdoor sun position and advances through the retained climate's day/night cycle. The sky uses separate horizon, lower-sky and upper-sky colors and hides the solar disc below the horizon. Nighttime directional illumination uses the weather's night colors and an approximate above-horizon path. Cached 4096-square shadow maps relight retained static geometry as the direction changes, including after time skips. Completed shadow maps blend on every presented frame over the measured update interval, avoiding the visible once-per-second shadow jumps. Bilinear comparison filtering and receiver-slope depth correction reduce shimmer on buildings. Alpha-tested surfaces preserve transparent holes.

Shadow work runs in batches of at most 128 indexed submissions or 2 ms of CPU submission time per frame; this is not a GPU timing guarantee. Two completed maps remain available during interpolation while a third map builds. The three maps add 192 MiB beyond retained resource and screen-target memory; their casters and coverage are limited to captured scenery. Interpolation can briefly soften moving shadow edges and follows completed captures with a small delay. Large time skips discard an obsolete in-progress map and rebuild from the new clock.

Live engine weather changes take precedence. If an in-progress weather blend freezes indoors, Windowsill completes that blend using its last observed rate, or a one-game-hour full-transition fallback when no rate was observed. It does not select later random weather, update global Sky state, or load exterior gameplay cells. The palette continues to change with time even if the engine stops updating outdoor colors.

This is an exterior lighting simulation. Image-space grading uses a fixed outdoor contrast pivot; view-dependent eye adaptation, bloom and renderer-specific postprocessing are not copied from the room or reproduced exactly.

Version 0.2.19 replaces the round procedural snow overlay with perspective-sized sprites from the current/outgoing weather's particle texture, including texture replacers. Particle sizes, gravity, rotation, atlas layout, volume, density and transition thresholds come from the weather's shader-particle record. Exterior emitter wind is retained when available. Particles render behind the window and respect retained scenery depth, then receive the same glass and exterior grading as the view. Invalid or missing particle resources omit that layer. Particle placement, density conversion, rain streaking and shelter occlusion remain approximations; Skyrim's outdoor particle pass is not replayed.

Fire materials now preserve active float-controller curves for UV offsets/scales, opacity and emission intensity. They advance every presented frame, retain their capture phase and loop mode, and pause with the game. Numeric curve samples are retained without keeping exterior controller targets alive. Version 0.2.23 also preserves authored transforms beneath rotate-about-up and face-center billboard nodes, orienting flame cards toward the mapped indoor camera every frame. This addresses sideways fire cards reported near Windhelm's gate from Candlehearth. Other billboard modes keep their captured pose. Particle emitters, mesh deformation and other controller types remain unsupported. Restart Skyrim and capture outdoors again after updating.

Version 0.2.25 corrects unwanted flame roll introduced by the face-center calculation: the cards now use their authored up axis while facing the mapped camera. This prevents tilted or upside-down flames when viewed from the opposite side or above/below their capture height. Their placement and child offsets remain anchored to the same billboard pivots. In-game acceptance of the reported Candlehearth view remains pending.

## Window profiles

All discovered window materials can now receive an aperture without hand-drawn polygons. `AutoApertures=1` generates a texture-space mask for materials without a matching profile, using spatially averaged authored colors and normal-map evidence, sustained dark/beveled lines, and atlas padding. Paired bevels protect bright flat metal centers as well as bar edges. Fine glass mottling and isolated stains no longer produce fractional or opaque speckles in pane interiors. Generated masks use full glass/structure coverage; sampling still smooths their boundaries. A GPU cleanup closes enclosed disconnected clear patches of at most 64 mask texels, preserving larger connected openings and openings touching a texture border. Manual profiles are unaffected. Masks use the game's loaded resources, including texture replacers and exposed streaming mips. Composition generates at most one new mask per frame with a 1024-pixel longest edge, then reuses it with the material's UV transforms and wrap/clamp settings. During window matching, the current mesh can additionally generate one temporary analysis mask. The renderer uses these masks for glass composition and precipitation coverage. When automatic detection finds no usable glass on a retained upright window piece, Windowsill estimates an aperture from that piece, insetting each edge by one eighth of its size. The original window remains visible while initial analysis is pending.

The detector is heuristic: arbitrary textures do not encode a universal glass label. Neutral panes are the strongest case; smooth colored glass can be recognized with normal-map evidence. Ornate stained glass, gray stone/metal, unusual normal maps, low-resolution assets, and severely changed atlases can confuse detection. Inspect `DebugView=1` and use a precise override or exclusion where needed. Universal coverage and correct trim on every modded window are not established.

Automatic detection looks for `_em.dds` environment masks, `_g.dds` glow maps, and `_m.dds` material masks through Skyrim's resource system. It checks whether the maps agree with the diffuse before using them to find glass. If a glow map has a different fine pattern but highlights the same material, diffuse color and normal detail determine the pane boundaries. Aligned material masks can locate the glass when stronger evidence is unavailable. The diffuse then resolves narrow lead strips that the material mask blurs. The detector falls back to local diffuse and normal rules when needed. Unprofiled glow and mask textures are excluded from window discovery even when a mesh uses one as its diffuse texture.

[Windowsill.apertures](config/Windowsill.apertures) ships precise masks for verified vanilla diffuse textures. A mask applies when `DiffuseSHA256` matches the DDS that Skyrim resolves, including when an identical DDS is renamed. A texture replacer with different bytes uses automatic detection if it passes the window texture filters and `AutoApertures` is enabled. `AutoApertures=2` also regenerates matching general masks with glass coverage. Matching model/shape-specific profiles and empty masks take precedence. `AutoApertures=0` uses matching authored profiles, with the legacy brightness heuristic available separately.

To migrate an older custom profile, add `DiffuseSHA256` from the exact DDS used to author it. The [Aperture Editor](tools/aperture-editor/README.md) writes this hash when saving. Profiles without a hash are kept in the file and skipped in game.

Automatic detection accepts smooth tinted panes across the full saturation range. Warm textured panes can qualify through small normal variations in both tangent directions, measured over a nine-texel footprint; flat wooden backing and directional strip bevels remain structural. Wider color and brightness context protects broad dark metal beyond the local bevel search. Distant contrast requires a pigment change or deeply dark material, preserving ordinary shading within a pane. These are general material heuristics, not guaranteed semantic glass identification. Existing manual profiles can still be useful for ambiguous materials.

An exact profile identifies a window regardless of its texture name; `IncludeTextures` discovers other candidates (default `window`). `ExcludeTextures` overrides both paths. The default no longer excludes stained, temple, or palace windows. Existing customized INIs retain their own filters. The same discovery rules identify exterior host shells and interior panes.

Profiles match exact diffuse texture paths and can restrict a match to a model and shape. Paths are case insensitive and accept either slash style. Place specific overrides before general profiles.

Version 0.2.20 makes exterior building identification independent of camera and occlusion culling when looking for window materials. Entrance matching prefers the building's rotated reference bounds over nearby bounding-sphere centers, including when recovering a door link after entering.

Version 0.2.22 removes the global backface rejection introduced in 0.2.20 after reports of widespread holes and missing ground through Candlehearth windows. Retained scenery and shadow casters render both sides again. The building-identification fix, localized aperture reveals and texture-driven window masks remain active. Restart Skyrim and capture outdoors again after installing; in-game confirmation of restored ground is still pending.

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

Provide a [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) source checkout at `external/CommonLibSSE-NG` and a compatible installed dependency tree containing fmt, spdlog, DirectXTK, and the rapidcsv header. [THIRD_PARTY.md](THIRD_PARTY.md) records the dependency revisions used by this project. Dependencies and local build outputs are excluded from Git.

Configure, compile, and run the native checks:

```powershell
cmake -S . -B build -A x64 -DCOMMONLIB_SOURCE=./external/CommonLibSSE-NG -DDEPENDENCIES_ROOT=./build/dependencies/install
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

The DLL and release debug symbols are written to `build/bin/Release`. Keep the matching PDB when investigating a crash. Tests cover plugin resource lifetime, environment interpolation, aperture parsing and rasterization, geometry selection, scheduling, portal mapping, and software-rendered Direct3D shader behavior.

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
