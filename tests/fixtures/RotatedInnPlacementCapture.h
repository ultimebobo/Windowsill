// Replay an inn whose doorway yaw reverses the alignment of its window walls.
constexpr CapturedMesh rotatedInnMeshes[]{{"", ""}};
constexpr CapturedPane rotatedInnInside[]{
    {{143.412643f, 10.1199951f, 275.704132f}, {0, 1, 0}, 43.2016296f, 40.9615479f, 1, 0},
    {{105.494705f, 9.48464966f, 273.745087f}, {0, 1, 0}, 49.150116f, 41.6015625f, 1, 0},
    {{518.468689f, 112.139099f, 32.416626f}, {0, 1, 0}, 43.2015686f, 40.9615479f, 1, 0},
    {{478.689575f, 112.139099f, 31.1365891f}, {0, 1, 0}, 42.2416077f, 41.6015472f, 1, 0},
    {{710.529907f, 112.139099f, 32.416626f}, {0, 1, 0}, 43.2016602f, 40.9615479f, 1, 0},
    {{671.874695f, 112.139099f, 31.1365891f}, {0, 1, 0}, 42.2415771f, 41.6015472f, 1, 0},
};
constexpr CapturedPane rotatedInnOutside[]{
    {{58465.4961f, 198373.734f, 7620.56152f}, {.442556888f, .896740437f, 0}, 73.5820312f, 33.0268555f, 2, 0},
    {{58787.2109f, 198323.031f, 7859.96875f}, {.442556888f, .896740437f, 0}, 73.5820312f, 33.0273438f, 2, 0},
    {{58289.0547f, 198462.25f, 7620.56152f}, {.442386061f, .896824718f, 0}, 73.5703125f, 33.0268555f, 2, 0},
};
constexpr ExpectedPlacement rotatedInnExpected[]{
    {0, 1, rotatedInnOutside[1].center, rotatedInnOutside[1].normal, .12f, .12f, .5f},
    {1, 1, rotatedInnOutside[1].center, rotatedInnOutside[1].normal, .12f, .12f, .5f},
    {2, 0, rotatedInnOutside[0].center, rotatedInnOutside[0].normal, .12f, .12f, .5f},
    {3, 0, rotatedInnOutside[0].center, rotatedInnOutside[0].normal, .12f, .12f, .5f},
    {4, 2, rotatedInnOutside[2].center, rotatedInnOutside[2].normal, .12f, .12f, .5f},
    {5, 2, rotatedInnOutside[2].center, rotatedInnOutside[2].normal, .12f, .12f, .5f},
};
constexpr PlacementCapture rotatedInnCapture{
    0x14063121, 0x140575B2, {58844.8125f, 198252.297f, 7470.56787f},
    Mat4{{
        {.896750689f, -.442536056f, 0, 35043.0703f},
        {.442536056f, .896750689f, 0, -203791.609f},
        {0, 0, 1, -7583.67529f},
        {0, 0, 0, 1},
    }},
    {Mat4{{
        {.000261339766f, .0000898051585f, 0, -33.7567291f},
        {-.000140628676f, .000409239961f, 0, -73.2808228f},
        {0, 0, .00145271479f, -11.2028055f},
        {0, 0, 0, 1},
    }}, true},
    rotatedInnMeshes, rotatedInnInside, rotatedInnOutside, {}, rotatedInnExpected, {}, true,
};
