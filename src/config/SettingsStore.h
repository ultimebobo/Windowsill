// Load, publish, and persist live menu settings independently of the game engine.
#pragma once
#include "config/LiveSettings.h"
#include <filesystem>
#include <memory>
#include <mutex>

namespace ws
{
enum class SettingsSaveStatus { Ready, Saved, Failed };

struct SettingsSnapshot
{
    std::shared_ptr<const LiveSettings> current;
    std::shared_ptr<const LiveSettings> saved;
    bool compareGlass{};
    SettingsSaveStatus saveStatus{SettingsSaveStatus::Ready};

    // Select the glass values that should be rendered for this snapshot.
    const GlassSettings& EffectiveGlass() const { return compareGlass ? saved->glass : current->glass; }
};

class SettingsStore
{
  public:
    // Read the base INI and overlay the saved menu values on startup.
    void Load(const std::filesystem::path& basePath);

    // Share one immutable snapshot with the menu, capture, or renderer.
    SettingsSnapshot Read() const;

    // Publish an edited copy of the current settings on the game thread.
    void Publish(LiveSettings edited, bool compareGlass);

    // Discard pending edits on one menu page using the latest saved values on the game thread.
    void ResetPage(SettingsPage page);

    // Save current edits and update the comparison baseline on the game thread.
    bool Save();

  private:
    LiveSettings base;
    std::filesystem::path userPath;
    mutable std::mutex mutex;
    SettingsSnapshot snapshot;
};

// Access the settings store for this Skyrim process.
SettingsStore& GameSettings();
} // namespace ws
