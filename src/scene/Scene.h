// Manage exterior capture and publish interior frames for rendering.
#pragma once
#include "config/Config.h"
#include "scene/FrameSource.h"
#include "scene/SceneTransition.h"
#include "core/ProcessLifetime.h"

namespace ws
{
class SettingsStore;

class Scene final : public FrameSource
{
  public:
    // Use the active configuration for scene capture.
    explicit Scene(const Config& settings, const SettingsStore& live) : settings(settings), live(live) {}
    // Return the process-wide scene manager.
    static Scene& Get();
    // Update scene capture on the game thread.
    void Tick();
    // Release captured state after a save or game transition.
    void Reset();
    // Get the latest renderable interior frame.
    FramePublication GetFrame() override;

  private:
    Config settings;
    const SettingsStore& live;
    std::shared_ptr<const LiveSettings> appliedSettings;
    // Refresh the game-thread copy and invalidate capture or discovery when needed.
    void ApplySettings();
    // Stop publishing an interior frame.
    void ClearFrame();
    // Find the captured exterior entrance for this room.
    const Door* ResolveEntrance(RE::PlayerCharacter& player, RE::TESObjectCELL& cell);
    // Assemble the retained scenery and lighting inputs for the room.
    std::shared_ptr<Frame> BuildFrame(RE::TESObjectCELL& cell, const BuildingFacade& facade);
    // Log exterior weather transitions.
    void LogEnvironment(const Environment& environment, std::chrono::steady_clock::time_point now);
    // Capture scenery and door links around the player.
    void CaptureExterior(RE::PlayerCharacter& player, RE::TES& tes, RE::TESObjectCELL& cell,
                         std::chrono::steady_clock::time_point now);
    // Refresh interior inputs and publish the new frame.
    void UpdateInterior(RE::PlayerCharacter& player, RE::TESObjectCELL& cell,
                        std::chrono::steady_clock::time_point now);
    // Collect the panes used to match the current room.
    void RefreshPanes(RE::TESObjectCELL& cell, const Door& link,
                      std::chrono::steady_clock::time_point now);
    std::mutex updateMutex; // Serialize save/load reset with an in-flight game task.
    // Log a changed scene status.
    void Status(std::string message);
    std::mutex mutex;
    std::shared_ptr<const Frame> frame;
    SceneTransition transition;
    std::atomic_bool transitioning{true};
    std::shared_ptr<const Snapshot> snapshot;
    std::chrono::steady_clock::time_point lastCapture{}, lastPanes{}, lastWeatherLog{};
    RE::FormID currentCell{}, anchorDoor{};
    InteriorHeightRange interiorHeight;
    std::vector<Draw> panes;
    std::string lastStatus;
    RE::FormID loggedWeather{};
    WeatherTransition weatherTransition;
};
} // namespace ws
