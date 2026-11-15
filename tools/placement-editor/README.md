# Windowsill Placement Editor

The editor records expected exterior destinations for any interior in a
Windowsill mapping snapshot. Use those labels to compare future matcher
replays against a human-reviewed reference.

## Start

Run `tools/Start-PlacementEditor.cmd` from the source checkout. The launcher
requires Node.js 20 or newer. The editor opens the newest mapping capture in
the standard SKSE log directory and automatically loads prepared scenes that
match that capture.
It also accepts a mapping JSON from disk. Use `--capture-dir` for a different log
directory. The editor uses captured opening membership when available and
shows the main face of each window. Recessed glazing that shares a face is
shown together, including in older captures.

## Review

1. Choose an interior opening from the list or the interior view. Search by
   model, shape, reference ID, or opening number. Filter levels independently
   on either side.
2. Select the expected exterior opening in the scene or in the dropdown.
   **Place on wall** lets you click the architectural context and adjust the
   position, outward yaw, and acceptance tolerances before saving. It also
   accepts numeric coordinates. Yaw is measured in degrees from Skyrim +X
   toward +Y.
3. Use **Add alternative** when several destinations are acceptable, or
   **No usable destination** when the original glass should stay in place.
   **Next after save** moves through the filtered review queue.
4. Toggle **Current match** to overlay the game's rendered window position,
   including any move onto the façade. Label agreement uses the assigned
   destination before that move. Plan, elevation, orbit, and floor clipping
   help identify openings that overlap in projection.

Labels autosave in the browser at the launcher address. **Export labels**
downloads an `.expected.json` file for replay. Import works against the same
captured geometry and preserves unrelated reviews. The labels carry no model
meshes and are consumed by the offline validator.

```powershell
node tools/validate-window-placements.mjs <replayed-mapping.json> <labels.expected.json>
```

The validator reports agreement for every labeled opening and its member
surfaces. Exit code 1 means a placement disagreed. Exit code 2 indicates an
invalid or incompatible input. The input fingerprint permits matcher output
changes and reordered surfaces while checking that the compared geometry is
the same.

## Architectural context

The capture list shows known locations by name, including the Blue Palace,
the Winking Skeever, and the Temple of the Divines. When the local library has
an earlier export for the selected cell, the relevant view offers **Load
suggested scene**. The editor checks that a captured window reference and
model line up with the export before showing it. When the exterior host uses
a different reference ID, its model and mesh must line up with at least two
captured windows. The scene stays marked as an earlier export because other
parts may differ from the current load order.
This works for captures opened from disk as well as from the capture list.

Use Navmesh Generator's render-layer `scene.glb` for the interior and the
exterior from the same load order as the capture. Export the exterior cell
near the entrance, including neighboring cells if the building spans them.
The editor can open these files directly with the **Scene** controls. It uses
the exports' native Skyrim coordinates. The exterior wall picker uses the
visible scene triangles.

To prepare context for automatic loading and omit most clutter from large
exports, run the following for each side. The preparer retains captured
reference geometry and architectural meshes. Files go under the ignored
`build/placement-editor/geometry` directory and are tied to the capture's
input fingerprint. Scene files stay local. When no local scene is available,
you can still review the captured window markers and host outlines.

```powershell
node tools/placement-scene.mjs <mapping.json> <interior-scene.glb> interior
node tools/placement-scene.mjs <mapping.json> <exterior-scene.glb> exterior
```

To name a capture in the editor, pass the geometry directory and a quoted
display name after the `interior` argument.
