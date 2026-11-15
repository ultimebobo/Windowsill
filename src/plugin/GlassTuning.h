// Connect glass controls in the menu and the game's console to the live settings.
#pragma once
#include <cstddef>

namespace ws
{
// Register the session controls with Skyrim's setgs and getgs commands.
bool RegisterGlassConsole();

// Read the engine settings on the game thread and publish a complete preview.
void RefreshGlassPreview();

// Change a glass slider and its console value on the game thread.
void SetGlassValue(std::size_t index, float value);

// Select the saved INI or edited values on the game thread.
void CompareGlassWithIni(bool enabled);

// Restore the saved INI values and clear the comparison mode on the game thread.
void ResetGlassPreview();

// Add the optional menu pages when the running framework provides the required API.
void RegisterSettingsMenu();
} // namespace ws
