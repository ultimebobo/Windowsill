# Build the SKSE plugin, native tests, and optional offline DDS helper.
cmake_minimum_required(VERSION 3.25)
project(Windowsill VERSION 1.0.3 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)

# Supply these paths explicitly; no developer-specific path is embedded in the DLL.
set(COMMONLIB_PREBUILT "" CACHE PATH "CommonLibSSE-NG prebuilt bundle (include/ and lib/)")
set(COMMONLIB_SOURCE "" CACHE PATH "CommonLibSSE-NG source tree; build with this compiler")
set(DEPENDENCIES_ROOT "" CACHE PATH "Installed x64-windows-static-md vcpkg tree")
list(PREPEND CMAKE_PREFIX_PATH "${DEPENDENCIES_ROOT}")
find_package(spdlog CONFIG REQUIRED)
find_package(directxtk CONFIG REQUIRED)
if(COMMONLIB_SOURCE)
  if(NOT EXISTS "${COMMONLIB_SOURCE}/extern/openvr/headers/openvr.h" OR
     NOT EXISTS "${COMMONLIB_SOURCE}/extern/openvr/lib/win64/openvr_api.lib")
    message(FATAL_ERROR "Initialize the CommonLibSSE-NG OpenVR submodule before building Windowsill")
  endif()
  set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_VR ON CACHE BOOL "" FORCE)
  set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(SKSE_SUPPORT_PATCH_SAFETY OFF CACHE BOOL "" FORCE)
  set(RAPIDCSV_INCLUDE_DIRS "${DEPENDENCIES_ROOT}/include" CACHE PATH "" FORCE)
  add_subdirectory("${COMMONLIB_SOURCE}" CommonLibSSE)
  target_compile_options(CommonLibSSE PRIVATE /MP4)
elseif(NOT EXISTS "${COMMONLIB_PREBUILT}/lib/CommonLibSSE.lib")
  message(FATAL_ERROR "Set COMMONLIB_SOURCE or COMMONLIB_PREBUILT")
endif()

set(generated_include_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")

# Embed each HLSL file so consumers can compile it in memory at runtime.
function(embed_hlsl source header symbol)
  set(shader_path "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
  get_filename_component(shader_filename "${shader_path}" NAME)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shader_path}")
  set_source_files_properties("${shader_path}" PROPERTIES HEADER_FILE_ONLY TRUE)
  file(READ "${shader_path}" shader_hex HEX)
  string(REGEX REPLACE "(................................)" "\\1\n" shader_hex "${shader_hex}")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " shader_bytes "${shader_hex}")
  string(REPLACE " \n" "\n    " shader_bytes "${shader_bytes}")
  string(STRIP "${shader_bytes}" shader_bytes)
  file(CONFIGURE OUTPUT "${generated_include_dir}/${header}" CONTENT [=[
// Embedded bytes generated from @shader_filename@.
#pragma once

namespace ws
{
inline constexpr unsigned char @symbol@[] = {
    @shader_bytes@
};
} // namespace ws
]=] @ONLY)
endfunction()

embed_hlsl(src/rendering/Windowsill.hlsl WindowsillShaderSource.h windowsillShaderSource)
embed_hlsl(src/windows/TextureAperture.hlsl TextureApertureSource.h textureApertureSource)
embed_hlsl(src/windows/ApertureMaterialModel.hlsl ApertureMaterialModelSource.h apertureMaterialModelSource)
embed_hlsl(tools/TexturePreview.hlsl TexturePreviewSource.h texturePreviewSource)
add_library(WindowsillShaderSources INTERFACE)
target_include_directories(WindowsillShaderSources INTERFACE "${generated_include_dir}")

add_executable(WindowsillShaderCompiler tools/ShaderCompiler.cpp)
target_compile_definitions(WindowsillShaderCompiler PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(WindowsillShaderCompiler PRIVATE d3dcompiler)

# Compile every runtime entry point when its source or compiler changes, before any consumer builds.
function(compile_hlsl source header shader_namespace)
  set(output "${generated_include_dir}/${header}")
  add_custom_command(OUTPUT "${output}"
    COMMAND WindowsillShaderCompiler "${CMAKE_CURRENT_SOURCE_DIR}/${source}" "${output}"
      "${shader_namespace}" ${ARGN}
    DEPENDS WindowsillShaderCompiler "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
    VERBATIM
  )
  add_custom_target(${shader_namespace} DEPENDS "${output}")
  add_dependencies(WindowsillShaderSources ${shader_namespace})
endfunction()

compile_hlsl(src/rendering/Windowsill.hlsl WindowsillShaderBytecode.h render_bytecode
  VS vs_5_0 SkinnedVS vs_5_0 WaterPS ps_5_0 ScenePS ps_5_0 LODScenePS ps_5_0
  CopySceneryDepthPS ps_5_0 GlassPS ps_5_0 SkyVS vs_5_0 SkyPS ps_5_0 EntryPS ps_5_0
  ShadowPS ps_5_0 ParticleVS vs_5_0 ParticlePS ps_5_0)
compile_hlsl(src/windows/TextureAperture.hlsl TextureApertureBytecode.h aperture_bytecode
  MakeMask cs_5_0 ClassifyAtlas cs_5_0 ClassifyStainedGlass cs_5_0 CaptureApertureFeatures cs_5_0)
compile_hlsl(src/windows/ApertureMaterialModel.hlsl ApertureMaterialModelBytecode.h material_bytecode
  ClassifyMaterial cs_5_0)

# Fingerprint runtime inputs so logs distinguish dirty working-tree builds.
file(GLOB_RECURSE build_identity_inputs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*")
list(APPEND build_identity_inputs "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt" "${CMAKE_CURRENT_SOURCE_DIR}/tools/ShaderCompiler.cpp")
list(SORT build_identity_inputs)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${build_identity_inputs})
set(build_identity_content "")
foreach(build_input IN LISTS build_identity_inputs)
  file(SHA256 "${build_input}" build_input_hash)
  file(RELATIVE_PATH build_input_name "${CMAKE_CURRENT_SOURCE_DIR}" "${build_input}")
  string(APPEND build_identity_content "${build_input_name}:${build_input_hash}\n")
endforeach()
string(SHA256 windowsill_source_hash "${build_identity_content}")
file(CONFIGURE OUTPUT "${generated_include_dir}/BuildIdentity.h" CONTENT [=[
// Identify the maintained runtime source used to compile this plugin.
#pragma once
namespace ws { inline constexpr char buildIdentifier[] = "windowsill-source:@windowsill_source_hash@"; }
]=] @ONLY)

add_library(WindowsillProfiling STATIC src/core/PerformanceProfiler.cpp src/core/PerformanceProfiler.h)
target_include_directories(WindowsillProfiling PUBLIC src)
target_compile_definitions(WindowsillProfiling PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

add_library(WindowsillFacadeRefinement STATIC
  src/windows/WindowFacadePlacement.h
  src/windows/WindowFacadeRefinement.cpp
  src/windows/WindowFacadeRefinement.h
  src/windows/WindowFacadeRegistration.cpp
  src/windows/WindowFacadeTopology.cpp
  src/windows/WindowPlacementRules.cpp
  src/windows/WindowPlacementRules.h
)
target_include_directories(WindowsillFacadeRefinement PRIVATE src)

add_library(Windowsill SHARED
  src/config/Aperture.h
  src/config/ApertureProfiles.h
  src/config/Config.cpp
  src/config/Config.h
  src/config/GlassSettings.h
  src/config/LiveSettings.h
  src/config/SettingPresentation.h
  src/config/SettingsStore.cpp
  src/config/SettingsStore.h
  src/core/AssetPath.h
  src/core/GameTaskPump.h
  src/core/IncrementalTask.h
  src/core/LatestTaskWorker.h
  src/core/DeferredReleaseQueue.h
  src/core/IncrementalHash.h
  src/core/FrameUpdateGate.h
  src/core/AsyncFileWriter.h
  src/core/PCH.h
  src/core/PortalMath.h
  src/core/ProcessLifetime.h
  src/environment/AnimationClock.cpp
  src/environment/AnimationClock.h
  src/environment/EngineColors.h
  src/environment/EngineEnvironment.cpp
  src/environment/EngineEnvironment.h
  src/environment/EngineWeatherLayers.cpp
  src/environment/EngineWeatherLayers.h
  src/environment/Environment.cpp
  src/environment/Environment.h
  src/environment/EnvironmentPolicy.cpp
  src/environment/EnvironmentPolicy.h
  src/environment/EnvironmentSampling.h
  src/environment/EnvironmentSource.h
  src/environment/WeatherLayers.cpp
  src/environment/WeatherLayers.h
  src/geometry/Billboard.h
  src/geometry/AnimationTiming.h
  src/geometry/EffectAnimation.h
  src/geometry/GeometryCapture.cpp
  src/geometry/GeometryCapture.h
  src/geometry/LandscapeMaterial.h
  src/geometry/ProjectedMaterial.h
  src/geometry/VertexLayout.h
  src/geometry/TerrainLOD.h
  src/geometry/GeometryPolicy.h
  src/geometry/GeometryRanges.h
  src/geometry/HostGeometry.h
  src/geometry/MotionCapture.cpp
  src/geometry/MotionCapture.h
  src/geometry/PaneCaptureCache.h
  src/geometry/PaneCaptureCache.cpp
  src/geometry/ObjectMotion.h
  src/geometry/OwnedNodeGraph.h
  src/geometry/SurfacePolicy.h
  src/geometry/WaterMaterial.h
  src/plugin/GlassTuning.cpp
  src/plugin/GlassTuning.h
  src/plugin/SettingsMenu.cpp
  src/plugin/SettingsMenuHelp.h
  src/plugin/Plugin.cpp
  src/plugin/RuntimeCompatibility.h
  src/plugin/Windowsill.h
  src/rendering/D3DHelpers.h
  src/rendering/DrawBindings.cpp
  src/rendering/DrawBindings.h
  src/rendering/PipelineStateGuard.h
  src/rendering/SceneRenderHook.cpp
  src/rendering/SceneRenderHook.h
  src/rendering/ProjectionPolicy.h
  src/rendering/WindowVisibility.h
  src/rendering/WindowReveal.h
  src/rendering/RenderDevice.cpp
  src/rendering/RenderDevice.h
  src/rendering/RenderPipeline.cpp
  src/rendering/RenderPipeline.h
  src/rendering/Renderer.cpp
  src/rendering/Renderer.h
  src/rendering/RetainedTexture.h
  src/rendering/RetainedTextureCache.h
  src/rendering/Windowsill.hlsl
  src/rendering/ShadowPass.cpp
  src/rendering/ShadowPass.h
  src/rendering/ShadowPolicy.h
  src/scene/CaptureBudget.cpp
  src/scene/CaptureBudget.h
  src/scene/ExteriorCapture.cpp
  src/scene/ExteriorCapture.h
  src/scene/FrameSource.h
  src/scene/Scene.cpp
  src/scene/Scene.h
  src/scene/SceneDiscovery.cpp
  src/scene/SceneDiscovery.h
  src/scene/SceneTraversal.h
  src/scene/SceneVisibility.h
  src/scene/SceneTypes.h
  src/scene/SceneryDiagnostics.h
  src/rendering/SceneryReplay.h
  src/rendering/SceneryReplayWindow.h
  src/rendering/SceneryViewImage.h
  src/geometry/SceneryProbe.h
  src/geometry/TreeInstance.h
  src/scene/ExteriorLODRoots.h
  src/scene/TextureIdentity.cpp
  src/scene/TextureIdentity.h
  src/windows/FacadeMapping.h
  src/windows/MappingSnapshot.h
  src/windows/TextureAperture.h
  src/windows/EdgeAperture.h
  src/windows/ApertureContour.h
  src/windows/TextureAperture.hlsl
  src/windows/WindowAlignment.h
  src/windows/WindowCircles.h
  src/windows/WindowFacadeClamp.h
  src/windows/WindowArcAlignment.h
  src/windows/WindowNeighborhood.h
  src/windows/WindowMapping.cpp
  src/windows/WindowMapping.h
  src/windows/WindowPolicy.h
)
get_target_property(windowsill_sources Windowsill SOURCES)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" PREFIX "Source Files" FILES ${windowsill_sources})
target_include_directories(Windowsill PRIVATE src "${DEPENDENCIES_ROOT}/include")
target_link_libraries(Windowsill PRIVATE WindowsillFacadeRefinement WindowsillProfiling)
target_compile_definitions(Windowsill PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _UNICODE UNICODE)
target_compile_options(Windowsill PRIVATE /Zc:preprocessor /permissive- /EHsc /W3 /wd4005 /wd4200 /wd4201 /wd4265 /wd4996)
# Preserve optimized-release symbols for diagnosing future in-game crash dumps.
target_compile_options(Windowsill PRIVATE $<$<CONFIG:Release>:/Zi>)
target_link_options(Windowsill PRIVATE $<$<CONFIG:Release>:/DEBUG:FULL> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
target_precompile_headers(Windowsill PRIVATE src/core/PCH.h)
if(COMMONLIB_SOURCE)
  target_link_libraries(Windowsill PRIVATE CommonLibSSE::CommonLibSSE)
else()
  if(EXISTS "${COMMONLIB_PREBUILT}/TOOLSET_VERSION.txt")
    file(READ "${COMMONLIB_PREBUILT}/TOOLSET_VERSION.txt" bundle_toolset)
    string(REGEX MATCH "^[0-9]+\\.[0-9]+" bundle_major_minor "${bundle_toolset}")
    string(REGEX MATCH "^[0-9]+\\.[0-9]+" compiler_major_minor "${CMAKE_CXX_COMPILER_VERSION}")
    if(NOT bundle_major_minor STREQUAL compiler_major_minor)
      message(FATAL_ERROR "CommonLib/compiler toolset mismatch; use COMMONLIB_SOURCE to build it locally")
    endif()
  endif()
  target_include_directories(Windowsill PRIVATE "${COMMONLIB_PREBUILT}/include" "${COMMONLIB_PREBUILT}/extern/openvr/headers")
  target_compile_definitions(Windowsill PRIVATE ENABLE_SKYRIM_SE=1 ENABLE_SKYRIM_AE=1 ENABLE_SKYRIM_VR=1 HAS_SKYRIM_MULTI_TARGETING=1)
  target_link_libraries(Windowsill PRIVATE "${COMMONLIB_PREBUILT}/lib/CommonLibSSE.lib" "${COMMONLIB_PREBUILT}/lib/openvr_api.lib")
endif()
target_link_libraries(Windowsill PRIVATE WindowsillShaderSources spdlog::spdlog Microsoft::DirectXTK d3d11 dxgi d3dcompiler Advapi32 bcrypt Dbghelp Ole32 Version)
set_target_properties(Windowsill PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include(CTest)
add_executable(WindowsillTextureTool EXCLUDE_FROM_ALL tools/TextureTool.cpp tools/TexturePreview.hlsl)
add_executable(WindowsillApertureAnalysis EXCLUDE_FROM_ALL tools/ApertureAnalysis.cpp)
target_include_directories(WindowsillApertureAnalysis PRIVATE src)
target_include_directories(WindowsillTextureTool PRIVATE src)
target_compile_definitions(WindowsillTextureTool PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(WindowsillTextureTool PRIVATE WindowsillShaderSources Microsoft::DirectXTK d3d11 d3dcompiler)
set_target_properties(WindowsillTextureTool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
if(BUILD_TESTING)
  find_program(NODE_EXECUTABLE node REQUIRED)
  add_test(NAME runtime_shader_compilation_regression COMMAND "${NODE_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/runtime-shaders.test.mjs" "$<TARGET_FILE:Windowsill>"
    "$<TARGET_FILE:WindowsillShaderCompiler>")
  add_executable(WindowsillEdgeApertureTests tests/EdgeApertureTests.cpp)
  target_include_directories(WindowsillEdgeApertureTests PRIVATE src)
  add_test(NAME source_edge_apertures COMMAND WindowsillEdgeApertureTests)
  add_executable(WindowsillSettingsTests tests/SettingsTests.cpp src/config/SettingsStore.cpp)
  target_include_directories(WindowsillSettingsTests PRIVATE src)
  target_compile_definitions(WindowsillSettingsTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  add_test(NAME live_settings_persistence COMMAND WindowsillSettingsTests "${CMAKE_SOURCE_DIR}/config/Windowsill.ini")
  add_executable(WindowsillWindowAlignmentTests tests/WindowAlignmentTests.cpp)
  target_include_directories(WindowsillWindowAlignmentTests PRIVATE src)
  target_link_libraries(WindowsillWindowAlignmentTests PRIVATE WindowsillFacadeRefinement)
  add_test(NAME individual_window_alignment COMMAND WindowsillWindowAlignmentTests)
  add_executable(WindowsillReviewedPlacementTests
    tests/ReviewedPlacementTests.cpp
    tests/fixtures/CandlehearthPlacementCapture.h
    tests/fixtures/CathedralPlacementCapture.h
    tests/fixtures/CathedralEntrancePlacementCapture.h
    tests/fixtures/ReviewedPlacementCaptures.h
    tests/fixtures/FacadePlacementCaptures.h
    tests/fixtures/DoorwayLevelPlacementCapture.h
    tests/fixtures/SplitInnPlacementCapture.h
    tests/fixtures/RotatedInnPlacementCapture.h)
  target_include_directories(WindowsillReviewedPlacementTests PRIVATE src)
  target_link_libraries(WindowsillReviewedPlacementTests PRIVATE WindowsillFacadeRefinement)
  add_test(NAME reviewed_window_placements COMMAND WindowsillReviewedPlacementTests)
  add_executable(WindowsillTextureLifetimeTests tests/RetainedTextureTests.cpp)
  target_include_directories(WindowsillTextureLifetimeTests PRIVATE src)
  target_compile_definitions(WindowsillTextureLifetimeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillTextureLifetimeTests PRIVATE WindowsillProfiling d3d11)
  add_test(NAME retained_texture_lifetime COMMAND WindowsillTextureLifetimeTests)
  add_executable(WindowsillEnvironmentTests tests/EnvironmentPolicyTests.cpp src/environment/EnvironmentPolicy.cpp)
  target_include_directories(WindowsillEnvironmentTests PRIVATE src)
  add_test(NAME environment_sampling_policy COMMAND WindowsillEnvironmentTests)
  add_executable(WindowsillBillboardTests tests/BillboardTests.cpp)
  target_include_directories(WindowsillBillboardTests PRIVATE src)
  add_test(NAME retained_flame_billboards COMMAND WindowsillBillboardTests)
  add_executable(WindowsillLifetimeTests tests/LifetimeTests.cpp)
  target_include_directories(WindowsillLifetimeTests PRIVATE src)
  target_compile_definitions(WindowsillLifetimeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  add_test(NAME plugin_resource_lifetime COMMAND WindowsillLifetimeTests)
  add_executable(WindowsillAppearanceTests tests/AppearanceTests.cpp)
  target_include_directories(WindowsillAppearanceTests PRIVATE src)
  add_test(NAME appearance_environment_and_apertures COMMAND WindowsillAppearanceTests "${CMAKE_SOURCE_DIR}/config/Windowsill.apertures")
  if(COMMONLIB_SOURCE)
    add_executable(WindowsillRuntimeCompatibilityTests tests/RuntimeCompatibilityTests.cpp)
    target_include_directories(WindowsillRuntimeCompatibilityTests PRIVATE src)
    target_compile_options(WindowsillRuntimeCompatibilityTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_link_libraries(WindowsillRuntimeCompatibilityTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME desktop_runtime_compatibility COMMAND WindowsillRuntimeCompatibilityTests)
    add_executable(WindowsillLoadingPerformanceTests tests/LoadingPerformanceTests.cpp src/rendering/RenderDevice.cpp)
    target_include_directories(WindowsillLoadingPerformanceTests PRIVATE src)
    target_compile_definitions(WindowsillLoadingPerformanceTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(WindowsillLoadingPerformanceTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_precompile_headers(WindowsillLoadingPerformanceTests PRIVATE src/core/PCH.h)
    target_link_libraries(WindowsillLoadingPerformanceTests PRIVATE
      WindowsillShaderSources CommonLibSSE::CommonLibSSE d3d11 d3dcompiler)
    add_test(NAME cold_interior_initialization COMMAND WindowsillLoadingPerformanceTests)
    add_executable(WindowsillWeatherLayersTests tests/WeatherLayersTests.cpp src/environment/WeatherLayers.cpp)
    target_include_directories(WindowsillWeatherLayersTests PRIVATE src)
    target_compile_definitions(WindowsillWeatherLayersTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(WindowsillWeatherLayersTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_precompile_headers(WindowsillWeatherLayersTests PRIVATE src/core/PCH.h)
    target_link_libraries(WindowsillWeatherLayersTests PRIVATE CommonLibSSE::CommonLibSSE d3d11)
    add_test(NAME weather_layer_sampling COMMAND WindowsillWeatherLayersTests)
    add_executable(WindowsillComponentTests
      tests/ComponentTests.cpp tests/LandscapeRenderingTests.cpp src/geometry/PaneCaptureCache.cpp src/scene/CaptureBudget.cpp src/rendering/RenderDevice.cpp src/rendering/DrawBindings.cpp src/rendering/ShadowPass.cpp src/windows/WindowMapping.cpp)
    target_include_directories(WindowsillComponentTests PRIVATE src)
    target_compile_definitions(WindowsillComponentTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(WindowsillComponentTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_precompile_headers(WindowsillComponentTests PRIVATE src/core/PCH.h)
    target_link_libraries(WindowsillComponentTests PRIVATE
      WindowsillFacadeRefinement WindowsillShaderSources WindowsillProfiling CommonLibSSE::CommonLibSSE d3d11 d3dcompiler)
    add_test(NAME capture_and_render_components COMMAND WindowsillComponentTests)
    add_executable(WindowsillGeometryTests tests/GeometryTests.cpp)
    target_include_directories(WindowsillGeometryTests PRIVATE src)
    target_compile_options(WindowsillGeometryTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_link_libraries(WindowsillGeometryTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME static_geometry_discriminator COMMAND WindowsillGeometryTests)
  endif()
  add_test(NAME performance_trace_reporting COMMAND "${NODE_EXECUTABLE}" --test
    "${CMAKE_SOURCE_DIR}/tests/performance-report.test.mjs")
  add_executable(WindowsillProfilingTests tests/PerformanceProfilerTests.cpp)
  target_link_libraries(WindowsillProfilingTests PRIVATE WindowsillProfiling)
  add_test(NAME bounded_performance_profiling COMMAND WindowsillProfilingTests "${CMAKE_BINARY_DIR}")
  add_executable(WindowsillIncrementalCaptureTests tests/IncrementalCaptureTests.cpp)
  target_include_directories(WindowsillIncrementalCaptureTests PRIVATE src)
  target_compile_definitions(WindowsillIncrementalCaptureTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillIncrementalCaptureTests PRIVATE WindowsillProfiling bcrypt)
  add_test(NAME incremental_scene_capture COMMAND WindowsillIncrementalCaptureTests "${CMAKE_BINARY_DIR}")
  add_executable(WindowsillSkinOwnershipTests tests/SkinOwnershipTests.cpp)
  target_include_directories(WindowsillSkinOwnershipTests PRIVATE src)
  add_test(NAME skin_capture_ownership COMMAND WindowsillSkinOwnershipTests)
  add_executable(WindowsillTaskPumpTests tests/TaskPumpTests.cpp)
  target_include_directories(WindowsillTaskPumpTests PRIVATE src)
  add_test(NAME independent_scene_scheduler COMMAND WindowsillTaskPumpTests)
  add_executable(WindowsillMathTests tests/MathTests.cpp)
  target_include_directories(WindowsillMathTests PRIVATE src)
  add_test(NAME portal_mapping COMMAND WindowsillMathTests)
  add_executable(WindowsillShaderTests
    tests/ShaderTests.cpp
    tests/ShaderFixture.cpp
    tests/ShaderGeometryTests.cpp
    tests/ShaderGlassTests.cpp
    tests/ShaderLightingTests.cpp
  )
  target_include_directories(WindowsillShaderTests PRIVATE src)
  target_compile_definitions(WindowsillShaderTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillShaderTests PRIVATE WindowsillFacadeRefinement WindowsillShaderSources d3d11 d3dcompiler)
  add_test(NAME shader_render_and_occlusion COMMAND WindowsillShaderTests "${CMAKE_SOURCE_DIR}/config/Windowsill.apertures")
  add_executable(WindowsillTextureApertureTests tests/TextureApertureTests.cpp)
  target_include_directories(WindowsillTextureApertureTests PRIVATE src)
  target_compile_definitions(WindowsillTextureApertureTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillTextureApertureTests PRIVATE WindowsillShaderSources d3d11 d3dcompiler)
  add_test(NAME texture_driven_apertures COMMAND WindowsillTextureApertureTests)
  add_executable(WindowsillApertureMaterialTests tests/ApertureMaterialTests.cpp)
  target_include_directories(WindowsillApertureMaterialTests PRIVATE src)
  target_compile_definitions(WindowsillApertureMaterialTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillApertureMaterialTests PRIVATE WindowsillShaderSources d3d11 d3dcompiler)
  add_test(NAME shared_aperture_material_rules COMMAND WindowsillApertureMaterialTests)
endif()
