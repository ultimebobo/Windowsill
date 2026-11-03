# Development roadmap

The goal is a convincing exterior view that follows outdoor time and weather, preserves scenery detail, and replaces only verified glass regions. The implementation remains experimental and requires live visual acceptance.

## Implemented foundations

- Hierarchical correspondence using sill levels, signed wall rows, shape-context histograms, Hungarian row assignment and Needleman-Wunsch window sequences. Courtyard planes remain candidates; matches cannot cross levels or reverse facing. Extra windows receive explicit facade estimates. Full offline replays cover all 139 Blue Palace and 84 Dragonsreach exterior surfaces, including the entrance court, six ground lateral windows and eight upper main-hall windows. Numeric JSON snapshots and a reporting tool are enabled for further diagnosis; live visual/performance acceptance remains pending.
- Authored rotate-about-up/face-center billboard transforms replayed against the mapped indoor eye each Present, with authored-up roll constraints, copied child offsets, nested transforms, conservative rotating bounds and no retained exterior scene-node pointers.
- Captured effect-material UV, alpha and intensity float curves evaluated each Present; weather-record sprite precipitation with authored textures/settings and pane/scenery depth rejection. Native particle simulation, shelter masks and other animation controllers remain outstanding.
- Shared Solitude/Blue Palace SWindow03 aperture layout and configurable retention of the original rendered glass surface over exterior scenery.

- Retained exterior static resources, linked-door camera mapping, capture budgets, and independent game-thread scheduling.
- Process-lifetime scene/renderer/scheduler ownership to avoid resource releases and worker joins during DLL teardown, destination-cell attachment checks, and serialized save/load resets.
- Frozen visible sections of segmented object LOD and selected mesh LOD index ranges, preventing hidden low-detail surfaces from covering loaded detail.
- Two-sided retained scenery and shadow casters; global backface rejection was removed after live reports of missing ground. Shell obstruction removal remains limited to spatial proxy clipping and aperture reveals.
- Texture-driven aperture generation for unprofiled windows, optional texture-only mode, precise material/UV overrides, original-window fallback, aperture entry-depth clipping, and foreground occlusion.
- Clipping of identified object-LOD proxy fragments inside transformed building bounds. Detailed host geometry, doors, nearby scenery, and terrain remain without floor-height or proximity-based exclusions.
- Current-hour climate/weather interpolation, selected cloud resources, approximate sky and precipitation, and exterior fog/lighting.
- Authored-space lighting/color interpolation, six-face directional ambient, exterior weather image-space grading, an outdoor-anchored solar orbit, and cached static-scenery directional shadows that update after indoor time changes.
- Per-presentation interpolation between completed shadow generations, separately batched rebuilding, bilinear comparison filtering, and receiver-plane slope correction for stable building shadows.
- Infinite-far reversed exterior depth, with matching CPU visibility culling and separate original-projection room occlusion, to retain distant rooflines and closely spaced cap surfaces.
- Frustum-derived stable presentation projection, jitter-corrected game-depth lookup, and immediate four-sample spatial antialiasing, covering roof edges without temporal convergence.
- Receiver-plane shadow slopes solved in light space, independent of screen footprint; source decal flags, bounded reversed-depth bias, and read-only overlay rendering after opaque bases.
- Completion of frozen in-progress indoor weather blends using observed game-time rates, with live engine changes taking precedence and no global weather mutation.
- Material UV transforms, texture addressing, vertex colors/normals, normal maps, alpha testing, anisotropic filtering, and an output-resolution half-float exterior target.
- Glass transmission, tint, restrained distortion, Fresnel reflection, and roughness-filtered material cubemaps.
- Bounded skyline reservation with increased detail defaults, capture-drop diagnostics, typed terrain diffuse selection, terrain LOD normal/noise sampling, and static palette-colored effects with authored transparency.
- Material, mip, weather, aperture, and UV diagnostics with native and software-rendered regression coverage.

## Runtime integration

Verify a supported composition point after opaque interior rendering and before temporal resolve, postprocessing, and UI. Establish depth coordinates, render scale, camera jitter, graphics-state restoration, and resource lifetime before changing hooks. Add motion/history handling and matching exposure where required.

Acceptance: stable views during camera movement, resolution changes, menus, overlays, and repeated interior transitions, without temporal smearing or foreground errors.

## Live environment

Verify which exterior weather and climate state remains authoritative while indoors, including waiting, sleeping, and ordinary weather transitions. Current-hour record evaluation and bounded completion of frozen blends are implemented. Later random weather selection remains engine-owned; independently selecting weather would require exterior region context and a policy for reconciling it on exit.

Extend sky and material parity where feasible: cloud projection/layers, moons, aurora, lightning, precipitation, terrain layers, and exterior image-space effects.

Acceptance: matched outside/inside comparisons follow clear, overcast, rain, snow, sunrise, sunset, night, time skips, and transitions while remaining indoors.

## Scenery and geometry

Use diagnostics to distinguish loaded source detail, LOD, exposed mip ranges, UV decoding, transforms, filtering, and missing material features. Retaining a resource cannot recover detail that was never loaded. Measure GPU and memory use before changing budgets or adding quality settings.

Validate individual window correspondences and host bounds against multipart buildings, symmetric facades and interior overhauls. Add explicit correspondence overrides or richer surface segmentation where geometric inference is ambiguous. Check continuity between neighboring glass sections and cases where multiple painted openings share one connected surface. Investigate cases where broad bounds clip nearby scenery or incomplete bounds retain an obstruction. Measure multiple-window CPU submissions and GPU passes.

Acceptance: close and oblique views preserve available detail without unexplained blur, stretching, missing scenery, or host surfaces blocking the glass.

## Apertures and glass

Verify automatic coverage across vanilla atlases and replacers, especially neutral stone, thin leading and ornate stained glass. Keep exact identity restrictions for precise overrides and original-window fallback on missing/failed inputs. Automatic diffuse/normal-based masks extend coverage without distributing game textures; universal classification remains unverified.

Validate transmission, tint, reflection-source suitability, surface normals, and distortion from straight-on and grazing views, in daylight and at night. Keep distortion inside valid aperture/depth boundaries.

Source-texture hue filtering and bounded surface variation are implemented, with `GlassTint=0.65` as the default and software rendering coverage for colored, neutral, dark and sRGB glass.

Acceptance: opaque frames and painted bars remain intact, the original texture's glass color and surface character remain visible over the exterior, dark glass transmits the exterior, and foreground objects retain correct occlusion.

## Delivery

Keep native and package checks passing. Complete the live checks in [VALIDATION.md](VALIDATION.md), including representative farmhouse/city windows, texture replacers, and mesh/interior overhauls. Record performance and compatibility separately for each setup actually tested. Update configuration and documentation as behavior changes; automated checks alone do not establish visual acceptance.
