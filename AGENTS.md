# Windowsill project instructions

Write human-readable code. Use descriptive names, conventional formatting, and straightforward control flow. Follow the surrounding project's style and avoid dense or minified expressions.

Start each new or edited source file with a short header comment that explains its purpose. Use the file format's comment syntax and keep required directives, such as a shebang, in their required position.

## General rules and regression data

Change the Windowsill version only when the user explicitly asks for a version change.

Refer to a mod by name only when Windowsill uses code from that mod. Use generic descriptions for other mods and modlists throughout the project, including in source code, comments, documentation, and tests.

Never hardcode a result for a particular input. Derive production behavior from the available inputs using general rules. For window placement, use captured scene geometry and transforms. Do not add cell or building IDs, mesh-name exceptions, captured coordinates, per-window overrides, or lookups that reproduce reviewed placements. Keep expected placement labels and capture-specific values in test fixtures and offline validation. Add regression tests that exercise the same placement pipeline the renderer uses.

## Non-regression tests

Always add non-regression tests to make sure each new specification is met.

## Task completion

At the end of every task, including documentation and rules changes, rebuild the installable Windowsill mod ZIP in `dist`. Run `./Build.ps1 -DependenciesRoot <installed-dependency-path>` after the final edits and verify that the package checks pass. A DLL build alone is insufficient. Report the rebuilt ZIP path or explain what blocked packaging or validation.
