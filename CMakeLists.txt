cmake_minimum_required(VERSION 3.25)
project(Windowsill VERSION 0.2.30 LANGUAGES CXX)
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
  set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
  set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
  set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(SKSE_SUPPORT_PATCH_SAFETY OFF CACHE BOOL "" FORCE)
  set(RAPIDCSV_INCLUDE_DIRS "${DEPENDENCIES_ROOT}/include" CACHE PATH "" FORCE)
  add_subdirectory("${COMMONLIB_SOURCE}" CommonLibSSE)
  target_compile_options(CommonLibSSE PRIVATE /MP4)
elseif(NOT EXISTS "${COMMONLIB_PREBUILT}/lib/CommonLibSSE.lib")
  message(FATAL_ERROR "Set COMMONLIB_SOURCE or COMMONLIB_PREBUILT")
endif()
add_library(Windowsill SHARED
  src/Plugin.cpp
  src/Config.cpp
  src/Scene.cpp
  src/GeometryCapture.cpp
  src/CaptureBudget.cpp
  src/SceneDiscovery.cpp
  src/ExteriorCapture.cpp
  src/Environment.cpp
  src/EnvironmentPolicy.cpp
  src/EngineEnvironment.cpp
  src/WeatherLayers.cpp
  src/EngineWeatherLayers.cpp
  src/AnimationClock.cpp
  src/Renderer.cpp
  src/PresentationHooks.cpp
  src/RenderDevice.cpp
  src/DrawBindings.cpp
  src/ShadowPass.cpp
  src/RenderPipeline.cpp
  src/WindowMapping.cpp
)
target_include_directories(Windowsill PRIVATE src "${DEPENDENCIES_ROOT}/include")
target_compile_definitions(Windowsill PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _UNICODE UNICODE)
target_compile_options(Windowsill PRIVATE /Zc:preprocessor /permissive- /EHsc /W3 /wd4005 /wd4200 /wd4201 /wd4265 /wd4996)
# Preserve optimized-release symbols for diagnosing future in-game crash dumps.
target_compile_options(Windowsill PRIVATE $<$<CONFIG:Release>:/Zi>)
target_link_options(Windowsill PRIVATE $<$<CONFIG:Release>:/DEBUG:FULL> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
target_precompile_headers(Windowsill PRIVATE src/PCH.h)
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
target_link_libraries(Windowsill PRIVATE spdlog::spdlog Microsoft::DirectXTK d3d11 dxgi d3dcompiler Advapi32 bcrypt Dbghelp Ole32 Version)
set_target_properties(Windowsill PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include(CTest)
if(BUILD_TESTING)
  add_executable(WindowsillWindowAlignmentTests tests/WindowAlignmentTests.cpp)
  target_include_directories(WindowsillWindowAlignmentTests PRIVATE src)
  add_test(NAME individual_window_alignment COMMAND WindowsillWindowAlignmentTests)
  add_executable(WindowsillTextureLifetimeTests tests/RetainedTextureTests.cpp)
  target_include_directories(WindowsillTextureLifetimeTests PRIVATE src)
  target_compile_definitions(WindowsillTextureLifetimeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillTextureLifetimeTests PRIVATE d3d11)
  add_test(NAME retained_texture_lifetime COMMAND WindowsillTextureLifetimeTests)
  add_executable(WindowsillEnvironmentTests tests/EnvironmentPolicyTests.cpp src/EnvironmentPolicy.cpp)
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
    add_executable(WindowsillWeatherLayersTests tests/WeatherLayersTests.cpp src/WeatherLayers.cpp)
    target_include_directories(WindowsillWeatherLayersTests PRIVATE src)
    target_compile_definitions(WindowsillWeatherLayersTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(WindowsillWeatherLayersTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_precompile_headers(WindowsillWeatherLayersTests PRIVATE src/PCH.h)
    target_link_libraries(WindowsillWeatherLayersTests PRIVATE CommonLibSSE::CommonLibSSE d3d11)
    add_test(NAME weather_layer_sampling COMMAND WindowsillWeatherLayersTests)
    add_executable(WindowsillComponentTests
      tests/ComponentTests.cpp src/CaptureBudget.cpp src/RenderDevice.cpp src/DrawBindings.cpp src/ShadowPass.cpp src/WindowMapping.cpp)
    target_include_directories(WindowsillComponentTests PRIVATE src)
    target_compile_definitions(WindowsillComponentTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(WindowsillComponentTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_precompile_headers(WindowsillComponentTests PRIVATE src/PCH.h)
    target_link_libraries(WindowsillComponentTests PRIVATE CommonLibSSE::CommonLibSSE d3d11 d3dcompiler)
    add_test(NAME capture_and_render_components COMMAND WindowsillComponentTests)
    add_executable(WindowsillGeometryTests tests/GeometryTests.cpp)
    target_include_directories(WindowsillGeometryTests PRIVATE src)
    target_compile_options(WindowsillGeometryTests PRIVATE /Zc:preprocessor /permissive- /EHsc)
    target_link_libraries(WindowsillGeometryTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME static_geometry_discriminator COMMAND WindowsillGeometryTests)
  endif()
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
  target_link_libraries(WindowsillShaderTests PRIVATE d3d11 d3dcompiler)
  add_test(NAME shader_render_and_occlusion COMMAND WindowsillShaderTests "${CMAKE_SOURCE_DIR}/config/Windowsill.apertures")
  add_executable(WindowsillTextureApertureTests tests/TextureApertureTests.cpp)
  target_include_directories(WindowsillTextureApertureTests PRIVATE src)
  target_compile_definitions(WindowsillTextureApertureTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(WindowsillTextureApertureTests PRIVATE d3d11 d3dcompiler)
  add_test(NAME texture_driven_apertures COMMAND WindowsillTextureApertureTests)
endif()
