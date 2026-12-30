// Run the native WARP shader regression scenarios.
#include "ShaderFixture.h"
// Run the shader fixtures and report setup failures.
int main(int argc, char** argv)
try
{
    test::Require(argc == 2, "Expected shipped profile path");
    shader_test::ShaderFixture fixture(argv[1]);
    return test::Run({
        {"CheckHostClipping", [&] { fixture.CheckHostClipping(); }},
        {"CheckExteriorViewPosition", [&] { fixture.CheckExteriorViewPosition(); }},
        {"CheckTwoSidedScenery", [&] { fixture.CheckTwoSidedScenery(); }},
        {"CheckGlassOcclusion", [&] { fixture.CheckGlassOcclusion(); }},
        {"CheckRoomDepthCompatibility", [&] { fixture.CheckRoomDepthCompatibility(); }},
        {"CheckJitteredPaneDepth", [&] { fixture.CheckJitteredPaneDepth(); }},
        {"CheckPerspectivePaneOcclusion", [&] { fixture.CheckPerspectivePaneOcclusion(); }},
        {"CheckSceneComposition", [&] { fixture.CheckSceneComposition(); }},
        {"CheckStereoComposition", [&] { fixture.CheckStereoComposition(); }},
        {"CheckWindowBorderCoverage", [&] { fixture.CheckWindowBorderCoverage(); }},
        {"CheckProfileMasks", [&] { fixture.CheckProfileMasks(); }},
        {"CheckGlassReflections", [&] { fixture.CheckGlassReflections(); }},
        {"CheckGlassColorAndRetention", [&] { fixture.CheckGlassColorAndRetention(); }},
        {"CheckLighting", [&] { fixture.CheckLighting(); }},
        {"CheckShadowFiltering", [&] { fixture.CheckShadowFiltering(); }},
        {"CheckMaterialsAndSky", [&] { fixture.CheckMaterialsAndSky(); }},
        {"CheckRetainedLod", [&] { fixture.CheckRetainedLod(); }},
        {"CheckEffectsAndTerrain", [&] { fixture.CheckEffectsAndTerrain(); }},
        {"CheckDistantDepth", [&] { fixture.CheckDistantDepth(); }},
        {"CheckSpatialResolve", [&] { fixture.CheckSpatialResolve(); }},
        {"CheckWeatherSprites", [&] { fixture.CheckWeatherSprites(); }},
        {"CheckIndividualWindowViews", [&] { fixture.CheckIndividualWindowViews(); }},
        {"CheckHostContext", [&] { fixture.CheckHostContext(); }},
    });
}
catch (const std::exception& error)
{
    std::cerr << "Shader fixture setup failed: " << error.what() << '\n';
    return 1;
}
