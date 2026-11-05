#include "plugin/Windowsill.h"
#include "core/GameTaskPump.h"

SKSEPluginInfo(
  .Version={0,2,43,0},
  .Name="Windowsill"sv,
  .Author="Windowsill contributors"sv,
  // CommonLibSSE-NG selects the engine layouts for each runtime. Declaring this Dependent
  // without the post-629 flag makes SKSE reject the DLL before SKSEPlugin_Load is called.
  .StructCompatibility=SKSE::StructCompatibility::Independent,
  .RuntimeCompatibility=SKSE::VersionIndependence::AddressLibrary
);

namespace {
// Scene updates must not depend on a graphics hook being called. In particular,
// another renderer may present through a different swap-chain interface.
void StartScenePump() {
  const auto* tasks=SKSE::GetTaskInterface();
  if(!tasks){spdlog::error("SKSE task interface unavailable; scene updates cannot run");return;}
  // A jthread destructor joins its worker. Never run that destructor in DLL
  // detach under the Windows loader lock; the process owns this scheduler.
  if(ws::ProcessLifetime<ws::GameTaskPump>().Start([tasks](ws::GameTaskPump::Task task){tasks->AddTask(std::move(task));},[]{
        static bool first=true;
        if(first){spdlog::info("Game-thread scene updates active");first=false;}
        try {ws::Scene::Get().Tick();}catch(const std::exception& e){spdlog::error("Scene update failed: {}",e.what());}
      }))spdlog::info("Started independent game-thread scene scheduler");
}
}

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
  // CommonLib's default Init creates/truncates its own logger. Initialize it
  // first so our runtime and configuration diagnostics are not erased.
  SKSE::Init(skse,SKSE::InitInfo{.log=false});
  auto directory=SKSE::log::log_directory();
  if(directory) {
    auto sink=std::make_shared<spdlog::sinks::basic_file_sink_mt>((*directory/L"Windowsill.log").string(),true);
    auto logger=std::make_shared<spdlog::logger>("Windowsill",sink);spdlog::set_default_logger(logger);spdlog::set_level(spdlog::level::info);spdlog::flush_on(spdlog::level::info);
  }
  const auto version=skse->RuntimeVersion();
  spdlog::info("Windowsill 0.2.43 experimental; runtime {}",version.string());
  const std::array supported{REL::Version{1,5,97,0},REL::Version{1,6,640,0},REL::Version{1,6,659,0},REL::Version{1,6,1170,0},REL::Version{1,6,1179,0},REL::Version{1,7,99,0},REL::Version{1,7,104,0}};
  if(skse->IsEditor()||std::find(supported.begin(),supported.end(),version)==supported.end()) {spdlog::error("Runtime is outside the experimental target list; refusing to install hooks");return false;}
  ws::config.Load();
  if(directory)ws::config.mappingLogDirectory=*directory;
  if(!ws::config.enabled){spdlog::info("Disabled in INI");return true;}
  auto* messaging=SKSE::GetMessagingInterface();if(!messaging)return false;
  return messaging->RegisterListener([](SKSE::MessagingInterface::Message* message){
    switch(message->type) {
    case SKSE::MessagingInterface::kDataLoaded:
      StartScenePump();
      if(!ws::Renderer::Get().Install())spdlog::error("Could not install D3D11 renderer; no window changes applied");break;
    case SKSE::MessagingInterface::kPreLoadGame:
    case SKSE::MessagingInterface::kNewGame:
      ws::Scene::Get().Reset();break;
    default:break;
    }
  });
}
