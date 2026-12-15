#include "ixion/core/AABB.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/core/Transform.h"

#include <cmath>
#include <cstdio>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

void TestTransformComposition() {
    Transform tr{};
    tr.position = Vec3{10.0f, 0.0f, 0.0f};
    tr.rotation = glm::angleAxis(math::ToRadians(90.0f), kWorldUp);
    tr.scale    = Vec3{2.0f, 1.0f, 1.0f};

    // Local +X scaled by 2 -> (2,0,0), rotated +90 deg around +Y (RH) -> (0,0,-2), translated -> (10,0,-2)
    const Vec3 worldPoint = tr.TransformPoint(Vec3{1.0f, 0.0f, 0.0f});
    IX_TEST_CHECK(math::ApproxEqual(worldPoint, Vec3{10.0f, 0.0f, -2.0f}, 1e-4f));

    // Basis vectors remain orthonormal
    IX_TEST_CHECK(math::ApproxEqual(tr.Right(),   Vec3{ 0.0f, 0.0f, -1.0f}, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(tr.Up(),      Vec3{ 0.0f, 1.0f,  0.0f}, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(tr.Forward(), Vec3{-1.0f, 0.0f,  0.0f}, 1e-4f));

    // Quaternion <-> Euler roundtrip
    const Vec3 eulerIn{math::ToRadians(15.0f), math::ToRadians(35.0f), math::ToRadians(-10.0f)};
    Transform eulerTr{};
    eulerTr.SetEulerRadians(eulerIn);
    const Vec3 eulerOut = eulerTr.GetEulerRadians();
    IX_TEST_CHECK(math::ApproxEqual(eulerIn, eulerOut, 1e-4f));
}

void TestVulkanProjectionsAndView() {
    const f32 zNear = 0.1f;
    const f32 zFar  = 100.0f;
    const Mat4 proj = math::PerspectiveVulkan(math::ToRadians(60.0f), 16.0f / 9.0f, zNear, zFar);

    // Y-flip active for Vulkan NDC
    IX_TEST_CHECK(proj[1][1] < 0.0f);

    // Near plane maps to Z = 0.0 in Vulkan [0, 1] depth range
    const Vec4 nearClip = proj * Vec4{0.0f, 0.0f, -zNear, 1.0f};
    const f32  nearNdcZ = nearClip.z / nearClip.w;
    IX_TEST_CHECK(math::ApproxEqual(nearNdcZ, 0.0f, 1e-4f));

    // Far plane maps to Z = 1.0 in Vulkan [0, 1] depth range
    const Vec4 farClip = proj * Vec4{0.0f, 0.0f, -zFar, 1.0f};
    const f32  farNdcZ = farClip.z / farClip.w;
    IX_TEST_CHECK(math::ApproxEqual(farNdcZ, 1.0f, 1e-4f));

    // Point above camera (+Y in view space) maps to negative Y in Vulkan NDC (top of screen)
    const Vec4 topClip = proj * Vec4{0.0f, 1.0f, -2.0f, 1.0f};
    IX_TEST_CHECK((topClip.y / topClip.w) < 0.0f);

    // LookAt right-handed check
    const Mat4 view = math::LookAt(Vec3{0.0f, 0.0f, 5.0f}, Vec3{0.0f, 0.0f, 0.0f});
    const Vec4 originInView = view * Vec4{0.0f, 0.0f, 0.0f, 1.0f};
    IX_TEST_CHECK(math::ApproxEqual(Vec3(originInView), Vec3{0.0f, 0.0f, -5.0f}, 1e-4f));
}

void TestAABB() {
    AABB empty{};
    IX_TEST_CHECK(!empty.IsValid());

    AABB unit{};
    unit.Expand(Vec3{-1.0f, -1.0f, -1.0f});
    unit.Expand(Vec3{ 1.0f,  1.0f,  1.0f});
    IX_TEST_CHECK(unit.IsValid());
    IX_TEST_CHECK(math::ApproxEqual(unit.Center(),  Vec3{0.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(unit.Extents(), Vec3{1.0f, 1.0f, 1.0f}));
    IX_TEST_CHECK(unit.Contains(Vec3{0.5f, -0.5f, 0.0f}));
    IX_TEST_CHECK(!unit.Contains(Vec3{1.1f, 0.0f, 0.0f}));

    AABB shifted{};
    shifted.Expand(Vec3{0.5f, 0.0f, 0.0f});
    shifted.Expand(Vec3{2.5f, 2.0f, 2.0f});
    IX_TEST_CHECK(unit.Intersects(shifted));

    AABB disjoint{};
    disjoint.Expand(Vec3{5.0f, 5.0f, 5.0f});
    disjoint.Expand(Vec3{6.0f, 6.0f, 6.0f});
    IX_TEST_CHECK(!unit.Intersects(disjoint));

    // Rotate unit cube 45 deg around Y and translate by (3, 4, 5)
    Transform tr{};
    tr.position = Vec3{3.0f, 4.0f, 5.0f};
    tr.rotation = glm::angleAxis(math::ToRadians(45.0f), kWorldUp);

    const AABB transformed = unit.TransformBy(tr.ToMatrix());
    const f32 sqrt2 = std::sqrt(2.0f);
    IX_TEST_CHECK(math::ApproxEqual(transformed.Center(),  Vec3{3.0f, 4.0f, 5.0f}, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(transformed.Extents(), Vec3{sqrt2, 1.0f, sqrt2}, 1e-4f));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Core Math test suite...");

    TestTransformComposition();
    TestVulkanProjectionsAndView();
    TestAABB();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL MATH TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "MATH TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}