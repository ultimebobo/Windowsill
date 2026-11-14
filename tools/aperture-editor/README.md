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
