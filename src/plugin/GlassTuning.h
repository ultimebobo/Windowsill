// Share the session glass preview between the game's console, menu, and renderer.
#pragma once
#include "config/GlassSettings.h"
#include <cstddef>
#include <optional>

namespace ws
{
struct GlassPreview
{
    GlassSettings values;
    bool compareWithIni{};
};

// Register the session controls with Skyrim's setgs and getgs commands.
bool RegisterGlassConsole();

// Read the engine settings on the game thread and publish a complete preview.
void RefreshGlassPreview();

// Copy the current preview, if initialized, from any thread.
std::optional<GlassPreview> ReadGlassPreview();

// Change a console-backed slider value on the game thread.
void SetGlassValue(std::size_t index, float value);

// Select the startup INI or edited values on the game thread.
void CompareGlassWithIni(bool enabled);

// Restore the startup INI values and clear the comparison mode on the game thread.
void ResetGlassPreview();

// Add the optional sliders when the running framework provides the required API.
void RegisterGlassMenu();
} // namespace ws
