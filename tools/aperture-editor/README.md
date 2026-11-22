# Windowsill Aperture Editor

Review and paint glass masks over local Skyrim textures. The editor is a standalone browser tool with a local DDS helper. It reads loose textures and Bethesda archives. Saved profiles and labels contain mask coordinates and source hashes.

## Start

Run these commands from the Windowsill source checkout. The launcher requires Node.js 20 or newer.

```powershell
cmake --build build --config Release --target WindowsillTextureTool
tools/Start-ApertureEditor.cmd
```

Keep the launcher open. The editor opens in your browser. Use **Browse** and **Scan textures** if your game folder is missing. You can pass `--source "D:\Games\Skyrim Special Edition\Data"` to the launcher and repeat it for unpacked texture replacers. The library lists each loose or archived variant separately. Choose the source your game uses.

Use the **Authored aperture** view to review the shipped profiles. Select **Texture only** for the original image. The shipped set covers the inspected vanilla window atlases, including their shared material variants. Empty profiles keep fake-room backdrops, glow cards, and stone opaque. Windhelm's `whwindow2.dds` appears in stock mesh references but had no DDS in the inspected archives.

## Paint

- Move the mouse over **Brush** and scroll to change size. The slider also works by drag or with the arrow keys.
- Hover over the texture to see the clipped paint footprint. Green adds glass and coral removes it. Left-click or drag to paint. Press **B** for glass or **E** for frame. Use **Rectangle** for a larger region.
- Trace a closed contour around a window panel with **Glass**, then click **Fill aperture** or press **F** and click inside. Fill turns the connected unpainted region into glass, using the authored mask as its boundary. Close any gaps first, since a gap lets the fill reach the outside. Diagonal contour pixels seal the boundary. Each click is one undoable edit. Press **Esc** or choose another tool to leave fill mode.
- Click **Select area** and drag around an aperture. Use **Copy** or **Ctrl+C**, then **Paste** or **Ctrl+V**. Line up the preview’s green glass and coral frame, then click to place it by its top-left corner. Paste clips at texture edges and can be undone as one edit. Press **Esc** to cancel placement.
- Press **Ctrl+Z** to undo or **Ctrl+Shift+Z** to redo. Scroll over the canvas to zoom. Right-drag, middle-drag, or Space + drag to pan.
- To edit a model- or shape-specific profile, enter its scope and click **Load this scope**.
- Window candidates without an authored profile automatically open an automatic preview. Enable **Preview authored textures on open too** (or start with `--preview-on-open`) to review the detector on every selection. You can also run **Preview automatic apertures** on demand. **Difference** compares the two masks and **Use detection as starting point** copies the preview into the editable mask.
- Automatic previews read normal, glow, and environment-map bindings from local meshes, including shared maps with different filenames. They use the first observed material binding for a preview; full validation checks every binding. Suffix companions (`_n.dds`, `_em.dds`, `_g.dds`, `_m.dds`) supply fallbacks where appropriate. Stage winning files together when a mod manager combines several sources.

## Save and install

Choose an **Output mod directory** and click **Save aperture** or press **Ctrl+S**. The default output is `build/aperture-editor-output`. The first save starts with the shipped profiles. Subsequent saves update the profile for the selected DDS contents, model, and shape scope and back up the previous profile file. Different DDS files at the same game path can each have a profile.

```text
My Aperture Mod/
  SKSE/Plugins/Windowsill.apertures
  Windowsill-labels/<id>.expected.json
```

Build and install the Windowsill DLL from this checkout before installing edited pixel masks. Enable the output as a higher-priority mod in your mod manager and restart Skyrim. Use the default `AutoApertures=1` to see the authored masks in game. Scoped overrides and empty masks also apply in mode 2.

Pixel masks use `MaskSize=width,height`. Each `MaskRow=y left,right ...` line declares half-open horizontal spans. Unlisted pixels remain opaque. `Size` determines the resolution of the uploaded runtime mask. Pixel and polygon profiles apply only to the DDS whose file hash matches `DiffuseSHA256`. To migrate a name-only profile, add the SHA-256 of its original DDS. For loose files, PowerShell's `Get-FileHash -Algorithm SHA256` reports the value.

## Regression checks

The four finalized masks in `tests/fixtures/apertures` cover rectangular panes, arched panes, circular stained glass, and full-height tracery. They contain expected coordinates and source hashes. Supply the matching local textures to run their coverage and island checks through the native detector shared with the renderer:

```powershell
$env:WINDOWSILL_APERTURE_SOURCE = (Resolve-Path 'build/aperture-review/input').Path
node --test tests/aperture-editor.test.mjs
```

Use another source directory when appropriate. Set `WINDOWSILL_APERTURE_LABEL` to a file or directory to check another finalized dataset. Unreviewed editor drafts are not regression references.

The same source directory also enables the classic/stained material regressions in `tests/fixtures/StainedGlassMaterials.mjs`. Supply both matching diffuse textures and their companion maps. These checks run the cached GPU palette classifier used by glass composition; texture names and expected categories remain test data. The native helper's `classify` mode returns a 1×1 unsigned 32-bit category after the usual eight-byte width/height header (`0` ordinary, `1` stained).

The same run checks selected structural-frame and colored-pane landmarks when their matching material is present. Rectangular references check each pane's four inner corner regions and the wood rails immediately above and below it independently. These partial checks do not designate an unreviewed full mask as finalized. Native regressions also cover warped, mask-confirmed glass triangles, coarse feathered glow over opaque bars, shaded grain along pane edges, magnified thin leading, red glass under aligned or mismatched glow, neutral panes with dark framing, and neutral frosted corners beyond a cooler oval glow marker. Corner recovery must retain warm and dark neutral framing and stop at protected separators.

Automatic generation uses classified glass as seeds. For irregular, sufficiently filled regions, it searches the loaded diffuse and normal evidence for four sustained material edges, verifies the completed enclosure, and fills its interior. Reverse-facing transitions, other substantial panes, sustained sloping sides, interior opaque inserts, and supported strokes prevent completion across frames. Very dark material remains opaque unless all four sides independently establish a physical relief enclosure. A proposed enclosure cannot cut through its glass seeds. Clean straight contours retain their classified boundary. This edge search supports elongated rectangles and does not require a glow map.

Closed contours are traced separately, including opaque holes and nested panes. Noisy straight runs receive a line fit and enclosed regions are rasterized with even-odd winding. Curvature and clean rasterized lines retain their samples. Work limits leave dense artwork unchanged. The existing repeated-pane fit remains available when normal and glow maps are supplied. The detector repeats its topology checks after any fit changes the mask.

The renderer and native helper call the same implementation. Ambiguous materials receive a shared image-feature classifier after source-edge completion. It uses authored colors, both material alpha channels, normal-map relief, integrated relative depth, three scales of material statistics, and neighboring source samples. Source downsampling averages texels before measuring features, preserving thin leading. Alpha is evidence of material, rather than a direct transparency switch. Normal-map Y orientation follows matching surface cross-partials.

Reliable authored boundaries, complete rectangular enclosures, and supported smooth emission retain their edge-derived masks. Small sources and uniform materials use the deterministic detector. Learned behavior contains no texture names, hashes, absolute coordinates, or per-texture overrides. The exported model uses native D3D11 decisions and needs no Python or ML runtime in the game. Temporary source statistics are bounded; completed masks remain cached per material, and the renderer prepares at most one new material per frame. Saved labels fingerprint feature extraction, edge fitting, and the exported model.

The native helper also reuses compiled shaders across offline validation cases in a `shader-cache` directory beside the executable. Cache keys include the complete HLSL source, entry point, target, and compilation flags. Invalid bytecode is recompiled; unwritable cache directories fall back to compilation.

### Full manual-set validation

Compare every unscoped shipped manual profile and the four finalized fixtures with the native detector:

```powershell
node tools/validate-apertures.mjs --source "D:\Games\Skyrim Special Edition\Data" --source build/aperture-review/input
node --test tests/aperture-validation.test.mjs
```

The report and raw masks go to `build/aperture-validation`. The latest editor output supplies reference profiles when present; otherwise shipped profiles are used. Pass `--profiles <file>` to select a revision explicitly. The report records its SHA-256. References are selected by DDS content hash, and every observed mesh-bound material variant is checked, including auxiliary maps whose editor previews are suppressed by discovery policy. Shape- and model-specific profiles are excluded because their texture alone does not describe their geometry. An unavailable alternate DDS identity is reported separately when the installed identity at that same path has been validated. Missing texture paths and fixtures fail validation. `--allow-missing` records missing references without failing that check. `--report-only` records coverage failures for investigation. Neither option accepts failed coverage.

Every vanilla texture and material variant must exceed 0.90 coverage independently. Coverage means intersection over union for masks containing glass and opaque agreement for empty references. Finalized fixtures retain their existing independent precision, recall, overlap, corner, rail, and topology checks. Contour length exposes ragged boundaries that area overlap can hide.

Automatic masks preserve aspect ratio within a budget of 1,048,576 texels. Elongated atlases can retain their native resolution when they fit that budget, preserving narrow leading without increasing the maximum mask allocation.

### Reproduce the shared material model

Training is optional and stays offline. Install `numpy`, `scipy`, and `lightgbm` in a Python environment, then capture the local source corpus and exact current reference revision:

```powershell
cmake --build build --config Release --target WindowsillTextureTool WindowsillApertureAnalysis
node tools/capture-aperture-corpus.mjs --source "D:\Games\Skyrim Special Edition\Data" --source build/aperture-review/input
node tools/prepare-aperture-features.mjs
python tools/train-apertures.py --manifest build/aperture-corpus/manifest.json --output build/aperture-model/refit
python tools/export-aperture-material-model.py build/aperture-model/refit/model.json src/windows/ApertureMaterialWeights.h
```

The feature exporter calls the renderer's source-only implementation. Its 72 stored bytes expose 131 logical features by fetching neighboring source samples on demand. The model uses 512 shared trees, with depth limited to 10. Training balances texture identities and frame boundaries across all material variants. Twenty percent of 128-pixel tiles are reserved, with a 32-pixel exclusion band around them; variants share the same split. All finalized fixture textures remain outside training. Coordinates and hashes select offline splits and references only.

Training outputs include exact reference-mask hashes, reserved tiles, model parameters, per-material full-mask scores, and held-out scores. Full vanilla-set acceptance and held-out generalization are reported separately. A passing known-texture result does not promise the same accuracy on replacement artwork. Rebuild the native helper and rerun full validation after exporting new weights.

The exported model's [offline provenance](../aperture-model/provenance.json) records its weights fingerprint, training split, separate learner scores, and final native acceptance results. Optional training regressions run with `python tests/aperture_training_test.py` in the same Python environment.
