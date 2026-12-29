// Preserve the affected street-wing panes and the mounted exterior glazing from the local scene export.
#pragma once

constexpr Vec3 streetWingEntrance{-55337.8672f, 101277.266f, -7824.7915f};
constexpr Mat4 streetWingPortal{{{-0.722250462f, 0.691631556f, 0, -110732.586f},
                                {-0.691631556f, -0.722250462f, 0, 37177.3633f},
                                {0, 0, 1, 123959.492f},
                                {0, 0, 0, 1}}};
constexpr HostVolume streetWingVolume{{{{-0.000266732124f, 0.000266732066f, 0, -41.0829811f},
                                        {-0.000413150294f, -0.000413150352f, 0, 18.6249371f},
                                        {0, 0, 0.00106100796f, 8.53403091f},
                                        {0, 0, 0, 1}}}, true};

constexpr CapturedMesh streetWingMeshes[]{{"mounted arch", "glass"},
                                           {"exterior replica a", "glass"},
                                           {"exterior replica b", "glass"},
                                           {"upper wing", "glass"}};
constexpr CapturedPane streetWingInterior[]{
    {{-1012.10413f, 2299.56055f, 116170.688f}, {0, 1, 0}, 174.534729f, 236.679688f, 1, 0},
    {{-960.051208f, 2299.56055f, 116136.203f}, {0, 1, 0}, 84.2401123f, 167.710938f, 1, 0},
    {{-426.605316f, 2299.07373f, 116171.219f}, {0, 1, 0}, 174.534637f, 236.679688f, 2, 0},
    {{-374.55249f, 2299.07373f, 116136.734f}, {0, 1, 0}, 84.2401123f, 167.710938f, 2, 0},
    {{-2715.67871f, -609.092407f, 116016.602f}, {0, 1, 0}, 66, 148, 3, 1},
    {{-3627.67871f, -609.092163f, 116016.602f}, {0, 1, 0}, 66, 148, 3, 1},
    {{1478.31982f, -1329.08069f, 116037.125f}, {1, 0, 0}, 104.008179f, 207.054688f, 4, 2},
};
constexpr Vec3 streetWingFacing{.707205f, .707008f, 0};
constexpr CapturedPane streetWingExterior[]{
    {{-55082.65993f, 101037.39762f, -7828.05101f}, streetWingFacing, 127.41886f, 172.78771f, 11, 0},
    {{-55055.79279f, 101010.52299f, -7853.22674f}, streetWingFacing, 61.49939f, 122.43716f, 11, 0},
    {{-55488.10524f, 101437.22574f, -7828.05101f}, streetWingFacing, 127.41886f, 172.78771f, 12, 0},
    {{-55461.23811f, 101410.35111f, -7853.22674f}, streetWingFacing, 61.49939f, 122.43716f, 12, 0},
    {{-55187.49196f, 101134.56949f, -7828.05101f}, streetWingFacing, 127.41886f, 172.78771f, 13, 0},
    {{-55160.62482f, 101107.69486f, -7853.22674f}, streetWingFacing, 61.49939f, 122.43716f, 13, 0},
    {{-53290.f, 100549.f, -7891.f}, {.703f, .712f, 0}, 64, 144.8f, 14, 3},
    {{-53195.f, 100455.f, -7891.f}, {.702f, .712f, 0}, 64, 144.8f, 14, 3},
};
