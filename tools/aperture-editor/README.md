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
- Automatic previews look for normal (`_n.dds`), environment (`_em.dds`), glow (`_g.dds`), and material (`_m.dds`) maps alongside the selected loose texture or in its archive. The detector checks each optional mask against the diffuse before using it. If a mod manager supplies maps from different mods, stage the winning files together to reproduce the game's inputs.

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

Repeated, nearly square panes with consistent straight edges receive a contour fit based on their detected regions. Aligned panes share the prevailing side boundaries; conservative top and bottom edges exclude narrow glow fringes on wood. Interior opaque features remain intact. Curved and elongated panes retain their original contours, and the detector repeats its topology checks after a fitted contour changes. This fit uses one bounded mask readback during initial generation; generated textures remain cached as before.

Automatic masks preserve aspect ratio within a budget of 1,048,576 texels. Elongated atlases can retain their native resolution when they fit that budget, preserving narrow leading without increasing the maximum mask allocation.
