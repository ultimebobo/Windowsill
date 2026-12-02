// Exercise environment behavior, authored window masks, and aperture selection.
#include "TestSupport.h"
#include "config/Aperture.h"
#include "windows/WindowPolicy.h"
#include "WindowCoverage.h"
#include "environment/Environment.h"
#include "rendering/ShadowPolicy.h"
#include "geometry/EffectAnimation.h"
#include "geometry/ObjectMotion.h"
#include "geometry/WaterMaterial.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
using namespace ws;
using test::Require;
namespace
{
// Verify retained material animation at the captured phase.
void CheckEffectAnimation()
{
    EffectCurve scroll{8, 0, 0, 2, .5f, 1, {0, 1, 2}};
    Require(std::abs(scroll.Value(.25) - .75f) < .0001f,
            "Authored flame UV curve did not advance between scene ticks");
    Require(std::abs(scroll.Value(2.25) - .75f) < .0001f, "Flame loop lost its captured phase");
    scroll.cycle = 1;
    Require(std::abs(scroll.Value(2) - 1.5f) < .0001f, "Reverse controller failed to reflect at its end");
    scroll.cycle = 2;
    Require(scroll.Value(100) == 2, "Clamped controller looped");
    scroll.cycle = 0;
    scroll.frequency = -1;
    Require(std::abs(scroll.Value(1) - 1.5f) < .0001f, "Backwards flame controller did not wrap");
    RenderParams flame;
    ApplyEffectCurves({EffectCurve{0, 0, 0, 1, 0, 1, {1, 3}}, EffectCurve{5, 0, 0, 1, 0, 1, {0, 1}},
                       EffectCurve{6, 0, 0, 1, 0, 1, {0, 2}}},
                      .25, flame);
    Require(flame.effect.w == 1.5f && flame.surface.z == .25f && flame.uvTransform.z == .5f,
            "Authored fire emission/opacity/UV channels were not applied");
}

// Follow a captured path through a nested mesh, including reverse playback and a portal transform.
void CheckObjectMotion()
{
    auto path = std::make_shared<TransformTrack>();
    path->cycle = 1;
    path->begin = 2;
    path->end = 4;
    path->phase = 5;
    path->samples = {{{0, 0, 0}}, {{8, 0, 0}, {0, 0, 0, 1}}};
    ObjectMotion motion;
    Mat4 reference = Mat4::Identity(), child = Mat4::Identity();
    reference.m[0][3] = 25000;
    child.m[0][3] = 2;
    motion.nodes = {{reference}, {Mat4::Identity(), path, 0}, {child, {}, 1}};
    const auto mid = EvaluateRigid(motion, Mat4::Identity(), {}, 0);
    Require(Distance2(Transform(mid, {}), {25004, 2, 0}) < .0001f,
            "Path playback lost the captured phase, parent transform or authored rotation");
    const auto reversed = EvaluateRigid(motion, Mat4::Identity(), {}, 1);
    Require(Distance2(Transform(reversed, {}), {25002, 0, 0}) < .0001f,
            "A reversing path advanced in the wrong direction");
    path->captureDelay = 3;
    const auto delayed = EvaluateRigid(motion, Mat4::Identity(), {}, 4);
    Require(Distance2(Transform(delayed, {}), Transform(reversed, {})) < .0001f,
            "a track sampled in a later capture slice advanced from the wrong clock");
    path->captureDelay = 0;
    path->cycle = 2;
    const auto final = EvaluateRigid(motion, Mat4::Identity(), {}, 100);
    Require(Distance2(Transform(final, {}), {25006, 0, 0}) < .0001f,
            "A one-shot transform failed to hold its final pose");
}

// Check slower fallback currents, authored velocities, and precise long-session phase wrapping.
void CheckWaterMotion()
{
    Require(WaterLayerFrequency(250, false) == 16.384f && WaterLayerFrequency(250, true) == 4,
            "World and mesh water UVs no longer describe the authored wavelength");
    const auto velocity = WaterScrollVelocity(270, .025f);
    Require(std::abs(velocity[0] + .025f) < .0001f && std::abs(velocity[1]) < .0001f,
            "Water record direction or authored speed changed");
    WaterMaterial water;
    for (std::size_t i = 0; i < water.layers.size(); ++i)
    {
        const auto fallback = WaterFallbackVelocity(i);
        const float layerIndex = static_cast<float>(i);
        const std::array<float, 2> original{.08f + .025f * layerIndex, -.06f + .04f * layerIndex};
        Require(fallback[0] != 0 && fallback[0] == original[0] * .25f && fallback[1] == original[1] * .25f,
                "Unassociated water stopped moving or lost its slower fallback current");
        water.layers[i] = {1, .5f, fallback[0], fallback[1]};
    }
    const auto flowing = WaterLayersAt(water, 4);
    Require(std::abs(flowing[0].z - .08f) < .0001f && std::abs(flowing[0].w + .06f) < .0001f,
            "Fallback water did not take four seconds to advance one original second");
    water.layers = {};
    water.phases[0] = {.25f, -.5f};
    const auto stationary = WaterLayersAt(water, 120);
    Require(stationary[0].z == .25f && stationary[0].w == -.5f,
            "An explicitly stationary water layer acquired a current");
    water.phases = {};
    water.layers = {{{2, .5f, .125f, -.25f}, {4, .25f, 0, .5f}, {1, 0, 0, 0}}};
    const auto layers = WaterLayersAt(water, 65536.5);
    Require(layers[0].x == 2 && layers[0].y == .5f && layers[0].z == .0625f && layers[0].w == -.125f &&
                layers[1].z == 0 && layers[1].w == .25f,
            "Water normal layers lost their scale, amplitude or wrapped scroll");
}

// Verify climate sunrise and sunset interpolation.
void CheckClimateTiming()
{
    Require(ParticleWeatherWeight(.1f, false, 128) == 0 && ParticleWeatherWeight(.9f, true, 128) == 0,
            "Weather particles ignored authored fade thresholds");
    Require(ParticleWeatherWeight(1, false, 255) == 1 && ParticleWeatherWeight(0, true, 0) == 1 &&
                ParticleWeatherWeight(.01f, true, 0) == 0,
            "Degenerate weather fade divided by zero");
    for (float hour = -48; hour <= 72; hour += 0.125f)
    {
        auto w = TimeWeights(hour, {});
        float sum = 0;
        for (auto v : w)
        {
            Require(v >= 0 && v <= 1, "Invalid time weight");
            sum += v;
        }
        Require(std::abs(sum - 1) < 1e-5f, "Time weights do not sum to one");
    }
    Require(TimeWeights(0, {})[3] == 1 && TimeWeights(24, {})[3] == 1, "Midnight wraps incorrectly");
    Require(TimeWeights(12, {})[1] == 1 && TimeWeights(7, {})[0] == 1 && TimeWeights(19, {})[2] == 1,
            "Climate color keys do not match time");
    Require(TimeWeights(8, {8, 10, 20, 22})[3] == 1 && TimeWeights(9, {8, 10, 20, 22})[0] == 1,
            "Climate sunrise ignored");
    Require(TimeWeights(12, {20, 1, 3, 2})[1] == 1, "Invalid climate timing was not rejected");
    Require(Mix({1, 0, 0, 0}, {0, 0, 1, 0}, 0.25f).x == 0.75f, "Weather transition blend incorrect");
    Require(SameHour(0, 24) && !SameHour(12, 8), "Stale engine sky clock accepted");
    const float engineBlend[]{.1f, .9f, 0, 0};
    auto engineWeights = ColorTimeWeights(0, 1, engineBlend, TimeWeights(7, {}));
    Require(engineWeights[1] == .9f && engineWeights[0] == .1f, "Engine sky color timing ignored");
    Require(ColorTimeWeights(9, 1, engineBlend, TimeWeights(12, {}))[1] == 1,
            "Invalid engine color keys accepted");
}

// Verify solar direction across the day and night cycle.
void CheckSolarPath()
{
    // Lighting must evolve without an exterior capture or an active Sky update.
    for (float h = -48; h < 72; h += .125f)
    {
        const auto s = SolarDirection(h, {4, 6, 20, 22});
        Require(std::abs(s.x * s.x + s.y * s.y + s.z * s.z - 1) < .00001f, "Sun direction is not normalized");
        const auto wrapped = SolarDirection(h + 24, {4, 6, 20, 22});
        Require(std::abs(s.z - wrapped.z) < .00001f, "Sun orbit does not repeat across days");
    }
    Require(SolarDirection(12, {}).z > .95f && SolarDirection(0, {}).z < -.95f,
            "Noon/midnight solar elevation incorrect");
    const auto beforeMidnight = SolarDirection(23.999f, {4, 6, 20, 22}),
               afterMidnight = SolarDirection(.001f, {4, 6, 20, 22});
    Require(std::abs(beforeMidnight.z - afterMidnight.z) < .001f,
            "Non-default climate sun jumps at midnight");
    const auto anchored = SolarDirection(12, {}, Float4{0, -.6f, .8f, 12}, true);
    Require(std::abs(anchored.y + .6f) < .00001f && std::abs(anchored.z - .8f) < .00001f,
            "Observed outdoor sun path was not preserved");
    auto sunTransform = Mat4::Identity();
    sunTransform.m[0][3] = 100000000;
    sunTransform.m[1][3] = -100000000;
    const auto preciseSun = TransformDirection(sunTransform, {.123f, .456f, .789f});
    Require(preciseSun.x == .123f && preciseSun.y == .456f,
            "Large world coordinates corrupted lighting directions");
}

// Verify weather blending across transitions.
void CheckWeatherTransitions()
{
    WeatherTransition transition;
    Require(transition.Update(1, 2, .2f, 100, true) == .2f, "Initial engine weather blend ignored");
    Require(std::abs(transition.Update(1, 2, .4f, 100.5f, true) - .4f) < .0001f,
            "Live engine transition ignored");
    Require(std::abs(transition.Update(1, 2, .4f, 101, false) - .6f) < .0001f,
            "Frozen indoor transition did not advance at observed rate");
    Require(transition.Update(1, 2, .4f, 149, false) == 1,
            "Sleep/multi-day skip left weather transition frozen");
    Require(transition.Update(1, 2, .8f, 150, false) == .8f, "Live engine weather failed to take precedence");
    Require(transition.Update(3, 1, .1f, 150.1f, false) == .1f,
            "New weather inherited the previous transition");
    Require(transition.Update(3, 1, .1f, 20, false) == .1f,
            "Rewinding the calendar did not reset transition state");
}

// Verify exterior shadow projection and sampling bounds.
void CheckShadowProjection()
{
    const Vec3 shadowCenter{50000, -70000, 2000};
    const auto shadow = DirectionalShadowView(shadowCenter, {0, 0, 1, 0}, 1000, 4096);
    Require(std::abs(Transform(shadow, shadowCenter).z - .5f) < .00001f,
            "Shadow volume lost its outdoor origin");
    Require(Transform(shadow, shadowCenter + Vec3{0, 0, 900}).z < Transform(shadow, shadowCenter).z,
            "Shadow depth runs away from the light");
    Require(SphereVisible(shadow, shadowCenter, 1) &&
                !SphereVisible(shadow, shadowCenter + Vec3{0, 0, 3000}, 1),
            "Shadow caster frustum is invalid");
    Require(!ShadowLightChanged({0, 0, 1}, {.0001f, 0, 1}) &&
                ShadowLightChanged({0, 0, 1}, {.02f, 0, .9998f}),
            "Shadow refresh repeats on tiny clock steps or ignores time skips");
    Require(ShadowBlend(0, 1) == 0 && ShadowBlend(.25f, 1) == .25f && ShadowBlend(.75f, 1) == .75f &&
                ShadowBlend(2, 1) == 1,
            "Shadow presentation still steps between clock samples");
    Require(ShadowBlend(-1, 1) == 0 && ShadowBlend(.05f, 0) == .5f,
            "Shadow blend duration/elapsed bounds failed");
    Require(ShadowBlendDuration(.7f) == .7f && ShadowBlendDuration(3600) == 2 &&
                ShadowBlendDuration(0) == .1f,
            "Menus or looking away left shadows blending for minutes");
}

// Verify the GPU and CPU limits for retained shadow casters.
void CheckShadowBatches()
{
    // A fragmented mesh alone can exceed a frame's submission budget. Resume
    // exactly where it stopped and keep culled draws from exhausting the CPU.
    struct Caster
    {
        std::vector<unsigned> ranges;
        bool visible{true};
    };
    std::vector<Caster> casters{{std::vector<unsigned>(300)}};
    for (unsigned i = 0; i < 300; ++i)
    {
        casters[0].ranges[i] = i;
    }
    casters.push_back({{300}, true});
    ShadowCursor cursor;
    std::vector<unsigned> submitted;
    auto batch = [&](auto expired)
    {
        return RenderShadowBatch(
            casters, cursor, [](const Caster& c) { return c.visible; },
            [&](unsigned r) { submitted.push_back(r); }, expired);
    };
    Require(!batch([] { return false; }) && submitted.size() == 128,
            "Shadow batch exceeded its GPU submission limit");
    Require(!batch([] { return false; }) && submitted.size() == 256,
            "Fragmented shadow mesh did not resume correctly");
    Require(batch([] { return false; }) && submitted.size() == 301,
            "Completed shadow map was not published after all ranges");
    for (unsigned i = 0; i < submitted.size(); ++i)
    {
        Require(submitted[i] == i, "Shadow batching skipped or duplicated caster ranges");
    }
    cursor = {};
    submitted.clear();
    Require(!batch([] { return true; }) && submitted.empty() && cursor.draw == 0,
            "Expired shadow CPU budget still submitted work");
    casters.assign(1000, Caster{{0}, false});
    cursor = {};
    unsigned visited = 0;
    Require(!RenderShadowBatch(
                casters, cursor,
                [&](const Caster&)
                {
                    ++visited;
                    return false;
                },
                [](unsigned) {}, [] { return false; }) &&
                visited == 256,
            "Culled shadow casters bypassed the CPU work limit");
}

// Verify that only the matching DDS contents and scope can select an authored mask.
void CheckAperturePolicies()
{
    const std::string originalHash(64, 'A');
    const auto original = ReadTextureDigest(originalHash);
    const auto replacement = ReadTextureDigest(std::string(64, 'b'));
    std::istringstream input("[textures/testwindow.dds]\nDiffuseSHA256=" + originalHash +
                             "\nDiffuseBytes=128\n"
                             "Size=100\nModel=Architecture/Test.nif\nShape=glass\nPolygon=10,10 40,10 40,90 "
                             "10,90\nPolygon=60,10 90,10 90,90 60,90\n");
    const auto profiles = ReadApertures(input);
    const auto& p = profiles.at(0);
    Require(p.Contains(.2f, .5f) && !p.Contains(.5f, .5f) && !p.Contains(.01f, .5f),
            "Frame or leading selected as glass");
    Require(p.diffuseDigest == ReadTextureDigest(std::string(64, 'a')) && p.diffuseBytes == 128,
            "Texture fingerprint parsing failed");
    Require(!p.Matches(original, "architecture/other.nif", "glass"), "Profile ignored model restriction");
    const auto explicitWindow = SelectWindow(profiles, "Textures\\Renamed.dds", original,
                                             "architecture/test.nif", "GLASS", {"window"}, {});
    Require(explicitWindow.candidate && explicitWindow.aperture == 0,
            "Renaming identical texture contents bypassed the authored aperture");
    Require(!SelectWindow(profiles, "textures/renamed.dds", original, "architecture/other.nif", "glass",
                          {"window"}, {})
                 .candidate,
            "Window discovery ignored profile model restriction");
    Require(!SelectWindow(profiles, "textures/renamed.dds", original, "architecture/test.nif", "frame",
                          {"window"}, {})
                 .candidate,
            "Window discovery ignored profile shape restriction");
    Require(!SelectWindow(profiles, "textures/testwindow.dds", original, "architecture/test.nif", "glass", {},
                          {"TEXTURES\\TEST"})
                 .candidate,
            "Verified glass bypassed the normalized texture exclusion");
    for (const auto& digest : {std::optional{replacement}, std::optional<TextureDigest>{}})
    {
        const auto unverified = SelectWindow(profiles, "textures/testwindow.dds", digest,
                                             "architecture/test.nif", "glass", {"window"}, {});
        Require(unverified.candidate && unverified.aperture == std::numeric_limits<unsigned>::max() &&
                    UseTextureAperture(profiles, unverified.aperture, 1) &&
                    !UseTextureAperture(profiles, unverified.aperture, 0),
                "Same-name replacement or missing hash used the original mask");
    }
    std::istringstream legacy("[textures/testwindow.dds]\nGlassOnly=1\n");
    Require(SelectWindow(ReadApertures(legacy), "textures/testwindow.dds", original, "", "", {"window"}, {})
                    .aperture == std::numeric_limits<unsigned>::max(),
            "Legacy name-only profile received authored coverage");
    Require(!UseTextureAperture(profiles, 0, 2),
            "Automatic detection bypassed a model/shape-specific override");
    auto general = profiles;
    general[0].model.clear();
    general[0].shape.clear();
    Require(!UseTextureAperture(general, 0, 1) && UseTextureAperture(general, 0, 2),
            "Verified/texture-only aperture precedence changed");
    auto overrides = profiles;
    overrides.push_back(p);
    overrides[1].model.clear();
    overrides[1].shape.clear();
    Require(
        SelectWindow(overrides, "textures/testwindow.dds", original, "architecture/test.nif", "glass", {}, {})
                    .aperture == 0 &&
            SelectWindow(overrides, "textures/testwindow.dds", original, "architecture/other.nif", "glass",
                         {}, {})
                    .aperture == 1,
        "Specific-first profile precedence changed");
    const auto mask = p.Rasterize(32);
    Require(mask[16 * 32 + 6] == 255 && mask[16 * 32 + 16] == 0, "Raster mask does not preserve leading");
    for (const auto text : {"[x]\nPolygon=0,0 100,0\n", "[x]\nSize=0\n", "[x]\nPolygon=nan,0 0,1 1,1\n",
                            "[x]\nGlassOnly=2\n", "[x]\nPolygon=0,0 10,0 10,10 garbage\n", "[x]\nUnknown=1\n",
                            "[x]\nDiffuseSHA256=abc\nGlassOnly=1\n", "[x]\nDiffuseBytes=0\nGlassOnly=1\n"})
    {
        bool rejected = false;
        try
        {
            std::istringstream bad(text);
            ReadApertures(bad);
        }
        catch (const std::exception&)
        {
            rejected = true;
        }
        Require(rejected, "Invalid aperture configuration accepted");
    }
}

// Verify inverse portal transforms preserve positions and directions.
void CheckPortalInverse()
{
    Mat4 m = ExteriorToInterior({100, 200, 300}, .4f, {5000, -6000, 800}, 1.7f, 0, 1.3f), inverse{};
    Require(Inverse(m, inverse), "Portal inverse failed");
    auto identity = m * inverse;
    for (unsigned i = 0; i < 4; ++i)
    {
        for (unsigned j = 0; j < 4; ++j)
        {
            Require(std::abs(identity.m[i][j] - (i == j ? 1 : 0)) < 0.002f,
                    "Inverse corrupted sky direction or camera mapping");
        }
    }
    Require(!Inverse(Mat4{}, inverse), "Singular camera matrix accepted");
}

// Verify shipped masks and their precedence for the corresponding vanilla DDS files.
void CheckShippedProfiles(const char* profilePath)
{
    std::ifstream file(profilePath);
    Require(bool(file), "Missing shipped aperture profiles");
    auto shipped = ReadApertures(file);
    Require(shipped.size() >= 27, "Missing supported vanilla profiles");
    for (const auto& profile : shipped)
    {
        Require(profile.diffuseDigest && profile.diffuseBytes > 0, "Shipped profile has no DDS fingerprint");
    }
    const auto& solitude = shipped.at(3);
    Require(SelectWindow(shipped, "Textures\\Architecture\\Solitude\\SWindow03.dds", solitude.diffuseDigest,
                         "architecture/solitude/interiors/slgcwalwin01.nif", "SLgCWalWin01:18", {"window"},
                         {"palace", "stained"})
                    .aperture == 3,
            "Blue Palace window not discovered through its shared atlas profile");
    const auto runtime =
        SelectWindow(shipped, "Data\\Textures\\Architecture\\Solitude\\SWindow03.dds", solitude.diffuseDigest,
                     "architecture/solitude/interiors/slgcdome01.nif", "frame", {"window"}, {});
    Require(runtime.aperture == 3 && !UseTextureAperture(shipped, runtime.aperture, 1) &&
                UseTextureAperture(shipped, runtime.aperture, 2),
            "The runtime atlas spelling changed authored mask precedence");
    const auto solitudeMask = solitude.Rasterize(2048);
    for (const auto uv : solitudeGlass)
    {
        Require(solitude.Contains(uv.x / 2048, uv.y / 2048) &&
                    solitudeMask[unsigned(uv.y) * 2048 + unsigned(uv.x)] == 255,
                "Solitude glass missing");
    }
    for (const auto uv : solitudeOpaque)
    {
        Require(!solitude.Contains(uv.x / 2048, uv.y / 2048) &&
                    solitudeMask[unsigned(uv.y) * 2048 + unsigned(uv.x)] == 0,
                "Solitude stone or leading selected as glass");
    }
    const auto& farm = shipped.at(0);
    const float paneColumns[]{90, 255, 415, 615, 770, 940};
    for (const float y : {100.f, 310.f, 550.f, 750.f})
    {
        for (const float x : paneColumns)
        {
            Require(farm.Contains(x / 1024, y / 1024), "Farmhouse pane missing");
        }
        for (const float x : {175.f, 340.f, 515.f, 690.f, 855.f})
        {
            Require(!farm.Contains(x / 1024, y / 1024), "Farmhouse mask removed vertical bars");
        }
    }
    for (const float y : {215.f, 435.f, 657.f, 900.f})
    {
        for (const float x : paneColumns)
        {
            Require(!farm.Contains(x / 1024, y / 1024), "Farmhouse mask removed horizontal bars or frame");
        }
    }
    const auto& windhelm = shipped.at(2);
    Require(windhelm.Contains(202.f / 2048, 125.f / 2048) && !windhelm.Contains(202.f / 2048, 200.f / 2048),
            "Windhelm diamond lattice intersection selected as glass");
    Require(windhelm.Matches(windhelm.diffuseDigest, "architecture/windhelm/interiorkits/wood/whintinn01.nif",
                             "Object01:4"),
            "Candlehearth shared atlas profile missing");
    for (const auto uv : {UVPoint{540, 175}, UVPoint{620, 175}, UVPoint{576, 310}, UVPoint{499, 375},
                          UVPoint{653, 375}, UVPoint{576, 440}})
    {
        Require(windhelm.Contains(uv.x / 2048, uv.y / 2048), "Windhelm small arched pane missing");
    }
    for (const auto uv : {UVPoint{577, 175}, UVPoint{576, 236}, UVPoint{576, 375}, UVPoint{460, 310},
                          UVPoint{695, 310}, UVPoint{490, 120}, UVPoint{675, 120}})
    {
        Require(!windhelm.Contains(uv.x / 2048, uv.y / 2048),
                "Windhelm arched cross, leading, bevel or wall selected as glass");
    }
    const auto archMask = windhelm.Rasterize(2048);
    Require(archMask[310 * 2048 + 576] == 255 && archMask[236 * 2048 + 576] == 0 &&
                archMask[175 * 2048 + 577] == 0,
            "Rasterized Windhelm arch lost glass or opaque cross");
    for (const auto uv : windhelmGlass)
    {
        Require(windhelm.Contains(uv.x / 2048, uv.y / 2048) &&
                    archMask[unsigned(uv.y) * 2048 + unsigned(uv.x)] == 255,
                "Windhelm edge, top, side or quarter-circle glass missing");
    }
    for (const auto uv : windhelmOpaque)
    {
        Require(!windhelm.Contains(uv.x / 2048, uv.y / 2048) &&
                    archMask[unsigned(uv.y) * 2048 + unsigned(uv.x)] == 0,
                "Windhelm leading, frame or outside wall overwritten");
    }
    // Cover the full height and width of all five tall lights, not just their
    // centers. The former three-rectangle mask missed both sides and all heads.
    for (const auto span :
         {UVPoint{456, 493}, UVPoint{528, 611}, UVPoint{642, 722}, UVPoint{757, 840}, UVPoint{880, 914}})
    {
        for (unsigned y = 1700; y <= 1970; y += 15)
        {
            for (unsigned x = unsigned(span.x); x <= unsigned(span.y); x += 5)
            {
                Require(archMask[y * 2048 + x] == 255, "Tall Windhelm glass contains an unmasked strip");
            }
        }
    }
    // Jorrvaskr uses the lower-left WRWindows01 lattice on both sides.
    const auto& whiterunDigest = shipped.at(9).diffuseDigest;
    for (const auto model : {"architecture/whiterun/wrinteriors/wrjorvaskr/wrintchstr01.nif",
                             "architecture/whiterun/wrbuildings/wrjorvaskr01.nif"})
    {
        const auto selected =
            SelectWindow(shipped, "Textures\\Architecture\\Whiterun\\WRWindows01.dds", whiterunDigest, model,
                         "glass", {"window"}, {"banner", "decal", "fxwindow"});
        Require(selected.candidate && selected.aperture < shipped.size() &&
                    !UseTextureAperture(shipped, selected.aperture, 1) &&
                    UseTextureAperture(shipped, selected.aperture, 2),
                "Jorrvaskr did not prefer the authored aperture in mode 1");
        const auto& whiterun = shipped[selected.aperture];
        Require(whiterun.Contains(42.f / 256, 169.f / 256) && !whiterun.Contains(42.f / 256, 160.f / 256),
                "Jorrvaskr lattice lost a pane or its opaque leading");
        Require(!UseTextureAperture(shipped, selected.aperture, 0),
                "Whiterun material bypassed profile-only mode");
        Require(!SelectWindow(shipped, "textures/architecture/whiterun/wrwindows01.dds", whiterunDigest,
                              model, "glass", {"window"}, {"wrwindows"})
                     .candidate,
                "Whiterun authored profile bypassed user exclusion");
    }
}

// Verify the Riton atlas matches by contents and keeps cupola stone and leading opaque.
void CheckRitonSolitudeProfile(const char* profilePath)
{
    std::ifstream input(profilePath);
    const auto profiles = ReadApertures(input);
    const auto digest = ReadTextureDigest("d73030fa1cbba73c9286716514db5b132a85457bee11c7bc1ae631df7f1bc7fa");
    const auto selected =
        SelectWindow(profiles, "Data\\Textures\\Architecture\\Solitude\\SWindow03.dds", digest,
                     "architecture/solitude/sbluepalace.nif", "sbluepalaceroofmeshwindows", {"window"}, {});
    Require(selected.candidate && selected.aperture < profiles.size() &&
                !UseTextureAperture(profiles, selected.aperture, 1),
            "Riton Solitude did not use its verified glass mask");
    const auto& profile = profiles[selected.aperture];
    Require(profile.diffuseBytes == 5592580 && profile.Contains(280.f / 1024, 835.f / 1024) &&
                profile.Contains(535.f / 1024, 175.f / 1024) && profile.Contains(791.f / 1024, 369.f / 1024),
            "Riton Solitude mask lost cupola, upper or rose glazing");
    Require(!profile.Contains(10.f / 1024, 260.f / 1024) && !profile.Contains(240.f / 1024, 830.f / 1024) &&
                !profile.Contains(374.f / 1024, 890.f / 1024),
            "Riton Solitude mask opened a stone return, surround or lead line");
}

// Verify non-square masks and suppression of a verified fake window.
void CheckPixelMasks()
{
    const std::string fakeHash(64, 'c');
    std::istringstream text("[textures/window.dds]\nSize=16\nMaskSize=16,8\n"
                            "MaskRow=0 0,1\nMaskRow=0 15,16\n"
                            "[textures/fakewindow.dds]\nDiffuseSHA256=" +
                            fakeHash + "\nMaskSize=1,1\n");
    const auto profiles = ReadApertures(text);
    const auto& profile = profiles.front();
    Require(profile.Contains(0, 0) && profile.Contains(.99f, .01f) && !profile.Contains(.5f, 0) &&
                !profile.Contains(0, .2f),
            "Non-square mask lost coverage or filled opaque pixels");
    const auto pixels = profile.Rasterize(16);
    Require(pixels[0] == 255 && pixels[15] == 255 && pixels[16] == 255 && pixels[32] == 0,
            "Rasterization misplaced authored spans");
    const auto fake = SelectWindow(profiles, "textures/fakewindow.dds", ReadTextureDigest(fakeHash), "", "",
                                   {"window"}, {});
    Require(!fake.candidate && !UseTextureAperture(profiles, fake.aperture, 2),
            "An empty authored mask left a fake window eligible for capture");
    const auto replaced =
        SelectWindow(profiles, "textures/fakewindow.dds", TextureDigest{}, "", "", {"window"}, {});
    Require(replaced.candidate && UseTextureAperture(profiles, replaced.aperture, 2),
            "An empty authored mask suppressed a different same-name texture");
}

// Prevent auxiliary textures from forming openings when drawn on their own geometry.
void CheckAuxiliaryWindowTextures()
{
    const std::string digest(64, 'd');
    std::istringstream text("[textures/testwindow_g.dds]\nDiffuseSHA256=" + digest +
                            "\nMaskSize=1,1\nMaskRow=0 0,1\n");
    const auto profiles = ReadApertures(text);
    for (const auto* texture : {"Data\\Textures\\TestWindow_G.dds", "textures/window_mask.dds",
                                "textures/window_em.dds", "textures/window_m.dds"})
    {
        Require(!SelectWindow(profiles, texture, {}, "", "", {"window"}, {}).candidate,
                "An unprofiled auxiliary map was treated as a physical window");
    }
    const auto authored = SelectWindow(profiles, "textures/testwindow_g.dds", ReadTextureDigest(digest), "",
                                       "", {"window"}, {});
    Require(authored.candidate && !UseTextureAperture(profiles, authored.aperture, 1),
            "Auxiliary discovery exclusions overrode a verified author decision");
    Require(SelectWindow(profiles, "textures/window.dds", {}, "", "", {"window"}, {}).candidate,
            "Auxiliary discovery exclusions suppressed ordinary glazing");
}
} // namespace
// Run appearance and authored-mask checks with the shipped profiles.
int main(int argc, char** argv)
{
    return test::Run({{"effect animation", CheckEffectAnimation},
                      {"retained object paths", CheckObjectMotion},
                      {"water normal motion", CheckWaterMotion},
                      {"climate timing", CheckClimateTiming},
                      {"solar paths", CheckSolarPath},
                      {"weather transitions", CheckWeatherTransitions},
                      {"shadow projection", CheckShadowProjection},
                      {"bounded shadow batches", CheckShadowBatches},
                      {"aperture selection", CheckAperturePolicies},
                      {"authored pixel masks", CheckPixelMasks},
                      {"auxiliary window textures", CheckAuxiliaryWindowTextures},
                      {"portal inverse", CheckPortalInverse},
                      {"shipped window profiles", [&]
                       {
                           Require(argc == 2, "Expected shipped profile path");
                           CheckShippedProfiles(argv[1]);
                           CheckRitonSolitudeProfile(argv[1]);
                       }}});
}
