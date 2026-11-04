#pragma once
#include "config/Config.h"
#include "scene/FrameSource.h"
#include "core/ProcessLifetime.h"

namespace ws
{
class Scene final : public FrameSource
{
  public:
    explicit Scene(const Config& settings) : settings(settings) {}
    static Scene& Get();
    void Tick(); // SKSE task queue / game thread only
    void Reset();
    std::shared_ptr<const Frame> GetFrame() override;

  private:
    const Config& settings;
    void ClearFrame();
    const Door* ResolveEntrance(RE::PlayerCharacter& player, RE::TESObjectCELL& cell);
    std::shared_ptr<Frame> BuildFrame(RE::TESObjectCELL& cell, const Door& link);
    void LogEnvironment(const Environment& environment, std::chrono::steady_clock::time_point now);
    void CaptureExterior(RE::PlayerCharacter& player, RE::TES& tes, RE::TESObjectCELL& cell,
                         std::chrono::steady_clock::time_point now);
    void UpdateInterior(RE::PlayerCharacter& player, RE::TESObjectCELL& cell,
                        std::chrono::steady_clock::time_point now);
    void RefreshPanes(RE::PlayerCharacter& player, RE::TESObjectCELL& cell, const Door& link,
                      std::chrono::steady_clock::time_point now);
    std::mutex updateMutex; // Serialize save/load reset with an in-flight game task.
    void Status(std::string message);
    std::mutex mutex;
    std::shared_ptr<const Frame> frame;
    std::shared_ptr<const Snapshot> snapshot;
    std::chrono::steady_clock::time_point lastCapture{}, lastPanes{};
    RE::FormID currentCell{}, anchorDoor{};
    std::vector<Draw> panes;
    std::string lastStatus;
    RE::FormID loggedWeather{};
    WeatherTransition weatherTransition;
};
} // namespace ws
