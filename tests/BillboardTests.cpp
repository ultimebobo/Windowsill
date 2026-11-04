#include "TestSupport.h"
#include "geometry/Billboard.h"
#include <array>
#include <limits>
#include <source_location>
using namespace ws;
using test::Require;
namespace
{
void Equal(Vec3 a, Vec3 b, float tolerance = .0001f,
           const std::source_location where = std::source_location::current())
{
    if (Distance2(a, b) > tolerance)
    {
        std::cerr << "Line " << where.line() << ": (" << a.x << ',' << a.y << ',' << a.z << ") != (" << b.x
                  << ',' << b.y << ',' << b.z << ")\n";
        throw std::runtime_error("Billboard transform mismatch");
    }
}
Mat4 AuthoredFlamePose()
{
    auto authored = Mat4::Identity();
    authored.m[1][1] = authored.m[2][2] = 0;
    authored.m[1][2] = -1;
    authored.m[2][1] = 1;
    return authored;
}
void CheckMappedFlame()
{
    // Vanilla FXfireWithEmbers01: local XY flame cards under a +90-degree X
    // billboard, making local Y point up in Skyrim's Z-up world.
    auto authored = AuthoredFlamePose();
    auto parent = Mat4::Identity();
    parent.m[0][3] = 134820;
    parent.m[1][3] = 34925;
    parent.m[2][3] = -12350;
    auto child = Mat4::Identity();
    child.m[0][3] = 30;
    child.m[1][3] = -8;
    const std::array steps{BillboardStep{parent}, BillboardStep{authored, 1}, BillboardStep{child}};
    const Vec3 pivot = Transform(parent, {});
    for (unsigned i = 0; i < 32; ++i)
    {
        const float angle = i * 6.2831853f / 32;
        const Vec3 direction{std::cos(angle), std::sin(angle), 0};
        const Vec3 eye = pivot + BillboardScale(direction, 1000) + Vec3{0, 0, 400};
        const auto result = BillboardModel(steps, Mat4::Identity(), eye);
        Equal(TransformDirection(result, {0, 1, 0}), {0, 0, 1});
        Equal(TransformDirection(result, {0, 0, 1}), direction);
        Equal(Transform(result, {0, 8, 0}), pivot + TransformDirection(result, {30, 0, 0}));
        // Portal yaw/translation/scale must commute with facing the mapped eye.
        const auto portal = ExteriorToInterior({100, 200, 300}, .4f, pivot, 1.7f, 0, 1.5f);
        const auto mapped = BillboardModel(steps, portal, Transform(portal, eye));
        // Float subtraction around 134000 world units rounds at 1/64 unit.
        Equal(Transform(mapped, {2, 3, 4}), Transform(portal, Transform(result, {2, 3, 4})), .0025f);
    }
}
void CheckFaceCenter()
{
    // Face-center cards pitch toward the current eye rather than keeping the
    // captured exterior camera's orientation. Offsets/scale stay authored.
    auto authored = AuthoredFlamePose();
    for (Vec3 eye : {Vec3{0, -100, 0}, Vec3{80, 30, 60}, Vec3{0, 100, 0}})
    {
        auto result = FaceBillboard(authored, 3, eye);
        auto target = eye;
        BillboardUnit(target);
        Equal(TransformDirection(result, {0, 0, 1}), target);
        Equal(Transform(result, {}), {});
        Require(std::abs(BillboardDot(TransformDirection(result, {1, 0, 0}),
                                      TransformDirection(result, {0, 1, 0}))) <= 1e-5f,
                "Face-center axes are not orthogonal");
    }
}
void CheckNestedBillboards()
{
    // Nested billboards evaluate after their parent's new orientation.
    auto authored = AuthoredFlamePose();
    auto nested = authored;
    nested.m[0][3] = 3;
    const std::array nestedSteps{BillboardStep{authored, 1}, BillboardStep{nested, 3}};
    const Vec3 nestedEye{100, 20, 10};
    const auto nestedResult = BillboardModel(nestedSteps, Mat4::Identity(), nestedEye);
    auto nestedDirection = nestedEye - Transform(nestedResult, {});
    BillboardUnit(nestedDirection);
    Equal(TransformDirection(nestedResult, {0, 0, 1}), nestedDirection);
}
void CheckFaceCenterRoll()
{
    const auto authored = AuthoredFlamePose();
    const Vec3 authoredUp{0, 0, 1};
    // The previous shortest-arc rotation from -Y to a raised +Y eye turned
    // authored up almost completely downward: the flame still faced the eye.
    const Vec3 rearEye{0, 100, 10};
    auto rearNormal = rearEye;
    BillboardUnit(rearNormal);
    const auto oldAxis = Vec3{-1, 0, 0};
    const float oldCosine = -rearNormal.y;
    const auto oldUp = BillboardScale(authoredUp, oldCosine) +
                       BillboardScale(BillboardCross(oldAxis, authoredUp), rearNormal.z);
    Require(BillboardDot(oldUp, authoredUp) < -.99f, "Previous flame roll failure was not reproduced");
    const auto rear = FaceBillboard(authored, 3, rearEye);
    Require(BillboardDot(TransformDirection(rear, {0, 1, 0}), authoredUp) > .99f,
            "Rear-facing flame turned upside down");
    for (float height : {-200.f, -10.f, 0.f, 10.f, 200.f})
    {
        Vec3 previousUp{};
        for (unsigned i = 0; i <= 360; ++i)
        {
            const float angle = i * 6.2831853f / 360;
            const Vec3 eye{100 * std::sin(angle), 100 * std::cos(angle), height};
            const auto result = FaceBillboard(authored, 3, eye);
            auto target = eye;
            BillboardUnit(target);
            auto expectedUp = authoredUp - BillboardScale(target, BillboardDot(authoredUp, target));
            BillboardUnit(expectedUp);
            const auto actualUp = TransformDirection(result, {0, 1, 0});
            Equal(TransformDirection(result, {0, 0, 1}), target);
            Equal(actualUp, expectedUp);
            Require(BillboardDot(actualUp, authoredUp) > 0, "Flame lost its authored upright axis");
            if (i)
            {
                Require(BillboardDot(actualUp, previousUp) > .999f,
                        "Flame roll snapped across adjacent camera angles");
            }
            previousUp = actualUp;
        }
    }
    // Looking directly along the authored up axis has a deterministic finite
    // fallback, including the opposite pole, with unchanged pivot and scale.
    for (float height : {-100.f, 100.f})
    {
        const auto result = FaceBillboard(authored, 3, {0, 0, height});
        Equal(TransformDirection(result, {1, 0, 0}), {1, 0, 0});
        Equal(TransformDirection(result, {0, 0, 1}), {0, 0, height / 100});
        Equal(Transform(result, {}), {});
    }
}
void CheckDegenerateViews()
{
    // Coincident eye, axis-aligned eye, invalid eye and unsupported mode retain
    // a finite authored pose. Anti-parallel views must turn through 180 degrees.
    auto authored = AuthoredFlamePose();
    for (Vec3 eye : {Vec3{}, Vec3{0, 0, 100}, Vec3{std::numeric_limits<float>::quiet_NaN(), 0, 0}})
    {
        const auto result = FaceBillboard(authored, 1, eye);
        for (unsigned r = 0; r < 4; ++r)
        {
            for (unsigned c = 0; c < 4; ++c)
            {
                Require(result.m[r][c] == authored.m[r][c], "Degenerate view lost the authored pose");
            }
        }
    }
    Equal(TransformDirection(FaceBillboard(authored, 1, {0, 100, 0}), {0, 1, 0}), {0, 0, 1});
    Equal(TransformDirection(FaceBillboard(authored, 0, {100, 0, 0}), {0, 0, 1}), {0, -1, 0});
}
} // namespace
int main()
{
    return test::Run({{"mapped flame cards", CheckMappedFlame},
                      {"face-center orientation", CheckFaceCenter},
                      {"face-center upright roll", CheckFaceCenterRoll},
                      {"nested billboards", CheckNestedBillboards},
                      {"degenerate views", CheckDegenerateViews}});
}
