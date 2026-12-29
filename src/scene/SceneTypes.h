// Define retained exterior scenery and the inputs published for an interior frame.
#pragma once
#include "core/PCH.h"
#include "environment/Environment.h"
#include "scene/BuildingFacade.h"
#include "geometry/GeometryRanges.h"
#include "geometry/EffectAnimation.h"
#include "geometry/Billboard.h"
#include "geometry/ObjectMotion.h"
#include "geometry/WaterMaterial.h"
#include "geometry/LandscapeMaterial.h"
#include "geometry/ProjectedMaterial.h"
#include "rendering/RetainedTextureCache.h"

namespace ws
{
struct WaterSurface
{
    WaterMaterial material;
    std::array<ComPtr<ID3D11ShaderResourceView>, 3> normals;
};

struct Draw
{
    // Keep engine texture owners alive as well as our independent D3D views.
    // Declared first so views are released before the last NiSourceTexture owner.
    std::vector<RE::NiPointer<RE::NiSourceTexture>> textureOwners;
    RE::NiPointer<RE::NiSourceTexture> normalOwner;
    std::vector<TextureLease> textureLeases;
    TextureLease normalLease;
    ComPtr<ID3D11Buffer> vertices, indices;
    ComPtr<ID3D11Buffer> probeVertices, probeIndices;
    ComPtr<ID3D11ShaderResourceView> diffuse, normal, environment, palette, terrainNoise;
    ComPtr<ID3D11ShaderResourceView> apertureEnvironmentMask, apertureGlow, apertureMaterialMask;
    std::vector<IndexRange> ranges;
    Mat4 world;
    Vec3 center;
    float radius{};
    std::uint64_t descriptor{};
    unsigned stride{}, uvOffset{}, colorOffset{}, normalOffset{}, count{}, aperture{UINT_MAX}, clampMode{3};
    bool fullPrecision{}, hasUV{}, hasColor{}, hasVertexNormal{}, diffuseSRGB{}, distant{}, objectLODProxy{},
        landscape{}, alphaBlend{}, decal{}, autoAperture{}, windowCandidate{}, structure{}, facadeDetail{};
    bool cullExteriorBackFaces{};
    Float4 uvTransform{1, 1, 0, 0};
    Float4 surface{-1, 4, 1, 0};
    Float4 effect{}; // effect shader, palette color, palette alpha, color scale
    Float4 tint{1, 1, 1, 1};
    Float4 detail{}; // model-space normals, landscape normal swizzle, LOD noise, ignore vertex opacity
    Float4 terrainLODRange{}; // captured outdoor loaded-region center XY and half extents
    std::optional<TerrainPatch> terrainPatch;
    std::vector<EffectCurve> animation;
    double captureDelay{};
    std::vector<BillboardStep> billboards;
    std::shared_ptr<const ObjectMotion> motion;
    std::shared_ptr<const WaterSurface> water;
    std::shared_ptr<const LandscapeSurface> landscapeLayers;
    std::shared_ptr<const ProjectedSurface> projectedSurface;
    unsigned landOffset{};
    std::int32_t materialFeature{-1}, diffuseRenderTarget{-1};
    std::uint64_t shaderFlags{};
    unsigned geometryType{}, vertexCount{};
    unsigned skinOffset{}, skinGroup{};
    unsigned objectLODGroup{};
    unsigned sourceBlend{6}, destinationBlend{7};
    std::string texture, shape, model;
    RE::FormID owner{};
    RE::FormID glazingHost{};
};
struct Snapshot
{
    using Shell = FacadeShell;
    std::vector<Draw> geometry;
    std::optional<std::vector<Draw>> placementGeometry;
    std::unordered_set<RE::FormID> incompletePlacementOwners;
    std::vector<Door> doors;
    // Entrance evidence over the shell-discovery area, independent of the
    // smaller radius used to resolve the player's actual transition.
    std::vector<Door> buildingEntrances;
    std::vector<Shell> shells;
    RE::FormID worldspace{};
    Vec3 origin;
    TerrainCoverage terrainCoverage;
    float captureRadius{30000};
    float hour{12};
    Environment environment;
    std::uint64_t retainedBytes{};
    unsigned omittedNormalMaps{};
    size_t candidateDraws{}, structureReferences{}, supportedStructures{}, retainedStructures{};
    struct MissingStructure
    {
        RE::FormID owner{};
        bool hadCandidate{};
    };
    std::vector<MissingStructure> missingStructures;
    double animationTime{};

    // Use the budgeted placement inputs, or the scene geometry for an unbudgeted snapshot.
    std::span<const Draw> PlacementGeometry() const
    {
        return placementGeometry ? std::span<const Draw>(*placementGeometry) : std::span<const Draw>(geometry);
    }
};
struct Frame
{
    std::shared_ptr<const Snapshot> exterior;
    std::vector<Draw> panes;
    Vec3 playerPosition{};
    Mat4 portal{Mat4::Identity()};
    float interiorScale{1};
    RE::FormID cell{};
    HostVolume hostVolume;
    HostVolume entranceVolume;
    RE::FormID host{};
    std::vector<RE::FormID> hostOwners;
    std::optional<Vec3> exteriorEntrance;
    InteriorHeightRange interiorHeight;
    Environment environment;
    Float4 reflection{0.04f, 0.04f, 0.04f, 0};
    struct Cloud
    {
        ComPtr<ID3D11ShaderResourceView> texture;
        Float4 params, color;
    };
    std::array<Cloud, 4> clouds;
    struct WeatherParticles
    {
        ComPtr<ID3D11ShaderResourceView> texture;
        Float4 shape, motion, atlas, volume;
        unsigned count{};
    };
    std::array<WeatherParticles, 2> particles;
};
} // namespace ws
