#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Scene.h"

#include <glm/geometric.hpp>

#include <cstdio>
#include <limits>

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

void TestVulkanProjectionAndBasis() {
    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetYawPitchRadians(0.0f, 0.0f);
    IX_TEST_CHECK(cam.SetPerspective(math::ToRadians(60.0f), 16.0f / 9.0f, 0.5f, 100.0f));

    // Right-handed glTF basis: forward = -Z, right = +X, up = +Y
    const Vec3 fwd   = cam.GetForward();
    const Vec3 right = cam.GetRight();
    const Vec3 up    = cam.GetUp();
    IX_TEST_CHECK(math::ApproxEqual(fwd, Vec3{0.0f, 0.0f, -1.0f}));
    IX_TEST_CHECK(math::ApproxEqual(right, Vec3{1.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(up, Vec3{0.0f, 1.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(glm::dot(right, up), 0.0f));
    IX_TEST_CHECK(math::ApproxEqual(glm::dot(fwd, right), 0.0f));
    IX_TEST_CHECK(math::ApproxEqual(glm::cross(right, up), -fwd));

    // Vulkan projection conventions: proj[1][1] < 0 and z in [0, 1]
    const Mat4 proj = cam.GetProjectionMatrix();
    IX_TEST_CHECK(proj[1][1] < 0.0f);

    const Mat4 vp = cam.GetViewProjectionMatrix();
    const Vec4 nearClip = vp * Vec4{0.0f, 0.0f, -0.5f, 1.0f};
    const Vec4 farClip  = vp * Vec4{0.0f, 0.0f, -100.0f, 1.0f};
    IX_TEST_CHECK(math::ApproxEqual(nearClip.z / nearClip.w, 0.0f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(farClip.z / farClip.w, 1.0f, 1e-4f));

    // LookAt consistency
    cam.SetPosition(Vec3{3.0f, 2.0f, 5.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});
    const Vec3 expectedDir = glm::normalize(Vec3{-3.0f, -2.0f, -5.0f});
    IX_TEST_CHECK(math::ApproxEqual(cam.GetForward(), expectedDir, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(glm::dot(cam.GetRight(), cam.GetUp()), 0.0f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(glm::dot(cam.GetForward(), cam.GetRight()), 0.0f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(glm::cross(cam.GetRight(), cam.GetUp()), -cam.GetForward(), 1e-4f));

    // LookAt degenerate target (same position) must be ignored cleanly
    const Vec3 prevFwd = cam.GetForward();
    cam.LookAt(cam.GetPosition());
    IX_TEST_CHECK(math::ApproxEqual(cam.GetForward(), prevFwd, 1e-5f));
}

void TestOrthographicAndValidation() {
    Camera cam{};

    // Reject invalid perspective parameters
    IX_TEST_CHECK(!cam.SetPerspective(0.0f, 1.5f, 0.1f, 100.0f));
    IX_TEST_CHECK(!cam.SetPerspective(-1.0f, 1.5f, 0.1f, 100.0f));
    IX_TEST_CHECK(!cam.SetPerspective(kPi, 1.5f, 0.1f, 100.0f));
    IX_TEST_CHECK(!cam.SetPerspective(math::ToRadians(60.0f), 0.0f, 0.1f, 100.0f));
    IX_TEST_CHECK(!cam.SetPerspective(math::ToRadians(60.0f), 1.5f, 0.0f, 100.0f));
    IX_TEST_CHECK(!cam.SetPerspective(math::ToRadians(60.0f), 1.5f, 10.0f, 5.0f));
    IX_TEST_CHECK(!cam.SetPerspective(std::numeric_limits<f32>::quiet_NaN(), 1.5f, 0.1f, 100.0f));

    // Reject invalid orthographic and aspect parameters
    IX_TEST_CHECK(!cam.SetOrthographic(0.0f, 1.5f, 0.1f, 100.0f));
    IX_TEST_CHECK(!cam.SetOrthographic(10.0f, -1.0f, 0.1f, 100.0f));
    IX_TEST_CHECK(!cam.SetOrthographic(10.0f, 1.5f, 10.0f, 10.0f));
    IX_TEST_CHECK(!cam.SetAspectRatio(0.0f));
    IX_TEST_CHECK(!cam.SetAspectRatio(-2.0f));
    IX_TEST_CHECK(!cam.SetAspectRatio(std::numeric_limits<f32>::infinity()));

    // Valid orthographic projection
    IX_TEST_CHECK(cam.SetOrthographic(10.0f, 2.0f, 1.0f, 51.0f));
    IX_TEST_CHECK(cam.GetProjection() == CameraProjection::Orthographic);
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetYawPitchRadians(0.0f, 0.0f);

    const Mat4 orthoProj = cam.GetProjectionMatrix();
    IX_TEST_CHECK(orthoProj[1][1] < 0.0f);
    const Mat4 orthoVp = cam.GetViewProjectionMatrix();
    const Vec4 nearP   = orthoVp * Vec4{0.0f, 0.0f, -1.0f, 1.0f};
    const Vec4 farP    = orthoVp * Vec4{0.0f, 0.0f, -51.0f, 1.0f};
    IX_TEST_CHECK(math::ApproxEqual(nearP.z / nearP.w, 0.0f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(farP.z / farP.w, 1.0f, 1e-4f));

    // Pitch clamping against gimbal lock
    cam.SetYawPitchRadians(0.0f, math::ToRadians(120.0f));
    IX_TEST_CHECK(math::ApproxEqual(cam.GetPitchRadians(), Camera::kMaxPitchRadians));
    cam.SetYawPitchRadians(0.0f, math::ToRadians(-120.0f));
    IX_TEST_CHECK(math::ApproxEqual(cam.GetPitchRadians(), -Camera::kMaxPitchRadians));
}

void TestVulkanFrustumExtraction() {
    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetYawPitchRadians(0.0f, 0.0f);
    IX_TEST_CHECK(cam.SetPerspective(math::ToRadians(60.0f), 1.0f, 1.0f, 100.0f));

    const Frustum frustum = cam.ComputeFrustum();

    // Points: inside center, just after zNear, just before zNear, behind camera, beyond zFar, outside L/R/T/B
    IX_TEST_CHECK(frustum.ContainsPoint(Vec3{0.0f, 0.0f, -10.0f}));
    IX_TEST_CHECK(frustum.ContainsPoint(Vec3{0.0f, 0.0f, -1.5f}));   // zNear * 1.5 -> inside
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{0.0f, 0.0f, -0.5f}));  // zNear * 0.5 -> outside Near
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{0.0f, 0.0f,  5.0f}));  // behind camera
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{0.0f, 0.0f, -120.0f}));// beyond zFar
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{-20.0f, 0.0f, -10.0f})); // outside Left
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{ 20.0f, 0.0f, -10.0f})); // outside Right
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{0.0f,  20.0f, -10.0f})); // outside Top
    IX_TEST_CHECK(!frustum.ContainsPoint(Vec3{0.0f, -20.0f, -10.0f})); // outside Bottom

    // AABB tests
    AABB centerBox{};
    centerBox.min = Vec3{-1.0f, -1.0f, -11.0f};
    centerBox.max = Vec3{ 1.0f,  1.0f,  -9.0f};
    IX_TEST_CHECK(frustum.IntersectsAABB(centerBox));

    // AABB straddling the right frustum border at z = -10 (half-width = 10 * tan(30 deg) ~= 5.7735)
    AABB borderBox{};
    borderBox.min = Vec3{5.0f, -1.0f, -11.0f};
    borderBox.max = Vec3{8.0f,  1.0f,  -9.0f};
    IX_TEST_CHECK(frustum.IntersectsAABB(borderBox));

    // AABB fully outside right border
    AABB outsideRightBox{};
    outsideRightBox.min = Vec3{10.0f, -1.0f, -11.0f};
    outsideRightBox.max = Vec3{12.0f,  1.0f,  -9.0f};
    IX_TEST_CHECK(!frustum.IntersectsAABB(outsideRightBox));

    // AABB behind camera / closer than near / beyond far
    AABB behindBox{};
    behindBox.min = Vec3{-1.0f, -1.0f, 2.0f};
    behindBox.max = Vec3{ 1.0f,  1.0f, 4.0f};
    IX_TEST_CHECK(!frustum.IntersectsAABB(behindBox));

    AABB tooCloseBox{};
    tooCloseBox.min = Vec3{-0.2f, -0.2f, -0.8f};
    tooCloseBox.max = Vec3{ 0.2f,  0.2f, -0.2f};
    IX_TEST_CHECK(!frustum.IntersectsAABB(tooCloseBox));

    AABB tooFarBox{};
    tooFarBox.min = Vec3{-1.0f, -1.0f, -150.0f};
    tooFarBox.max = Vec3{ 1.0f,  1.0f, -110.0f};
    IX_TEST_CHECK(!frustum.IntersectsAABB(tooFarBox));

    // Invalid (default empty) AABB must return false
    const AABB invalidBox{};
    IX_TEST_CHECK(!invalidBox.IsValid());
    IX_TEST_CHECK(!frustum.IntersectsAABB(invalidBox));
}

void TestCameraControllerAndEcs() {
    // 1. FreeFly mode
    Camera cam{};
    cam.SetPosition(Vec3{0.0f, 0.0f, 0.0f});
    cam.SetYawPitchRadians(0.0f, 0.0f);

    CameraController controller{};
    controller.mode             = CameraControlMode::FreeFly;
    controller.moveSpeed        = 4.0f;
    controller.sprintMultiplier = 2.0f;
    controller.lookSensitivity  = 0.01f;

    // Look inactive -> lookDelta has zero effect
    CameraControlInput in{};
    in.moveForward = 1.0f;
    in.moveRight   = 0.5f;
    in.moveUp      = 0.25f;
    in.lookDeltaX  = 100.0f;
    in.lookDeltaY  = 50.0f;
    in.lookActive  = false;
    in.sprint      = false;
    controller.Update(cam, in, 1.0f);

    IX_TEST_CHECK(math::ApproxEqual(cam.GetYawRadians(), 0.0f));
    IX_TEST_CHECK(math::ApproxEqual(cam.GetPitchRadians(), 0.0f));
    IX_TEST_CHECK(math::ApproxEqual(cam.GetPosition(), Vec3{2.0f, 1.0f, -4.0f}, 1e-4f));

    // Sprint + lookActive
    CameraControlInput sprintIn{};
    sprintIn.moveForward = 1.0f;
    sprintIn.lookDeltaX  = 10.0f;
    sprintIn.lookActive  = true;
    sprintIn.sprint      = true;
    controller.Update(cam, sprintIn, 0.5f);
    IX_TEST_CHECK(math::ApproxEqual(cam.GetYawRadians(), 0.1f, 1e-5f));
    IX_TEST_CHECK(glm::length(cam.GetPosition() - Vec3{2.0f, 1.0f, -4.0f}) > 3.9f);

    // Immunity to dt <= 0 and NaN inputs
    const Vec3 savedPos = cam.GetPosition();
    const f32  savedYaw = cam.GetYawRadians();
    controller.Update(cam, sprintIn, 0.0f);
    controller.Update(cam, sprintIn, -1.0f);
    controller.Update(cam, sprintIn, std::numeric_limits<f32>::quiet_NaN());
    CameraControlInput nanIn = sprintIn;
    nanIn.moveForward = std::numeric_limits<f32>::quiet_NaN();
    controller.Update(cam, nanIn, 1.0f);
    IX_TEST_CHECK(math::ApproxEqual(cam.GetPosition(), savedPos));
    IX_TEST_CHECK(math::ApproxEqual(cam.GetYawRadians(), savedYaw));

    // 2. Orbit mode: exact distance, clamp [min, max], always faces orbitTarget
    Camera orbitCam{};
    CameraController orbitCtrl{};
    orbitCtrl.mode             = CameraControlMode::Orbit;
    orbitCtrl.orbitTarget      = Vec3{1.0f, 2.0f, -3.0f};
    orbitCtrl.orbitDistance    = 6.0f;
    orbitCtrl.minOrbitDistance = 2.0f;
    orbitCtrl.maxOrbitDistance = 10.0f;
    orbitCtrl.lookSensitivity  = 0.01f;
    orbitCtrl.zoomSpeed        = 1.0f;

    CameraControlInput orbitIn{};
    orbitIn.lookActive = true;
    orbitIn.lookDeltaX = 50.0f;
    orbitIn.lookDeltaY = -20.0f;
    orbitIn.zoomDelta  = 1.5f; // Zoom in -> distance 4.5
    orbitCtrl.Update(orbitCam, orbitIn, 0.016f);

    IX_TEST_CHECK(math::ApproxEqual(orbitCtrl.orbitDistance, 4.5f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(glm::length(orbitCam.GetPosition() - orbitCtrl.orbitTarget), 4.5f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(glm::normalize(orbitCtrl.orbitTarget - orbitCam.GetPosition()),
                                    orbitCam.GetForward(), 1e-4f));

    // Clamp to minOrbitDistance and maxOrbitDistance
    CameraControlInput zoomClampMin{};
    zoomClampMin.zoomDelta = 100.0f;
    orbitCtrl.Update(orbitCam, zoomClampMin, 0.016f);
    IX_TEST_CHECK(math::ApproxEqual(orbitCtrl.orbitDistance, 2.0f, 1e-4f));

    CameraControlInput zoomClampMax{};
    zoomClampMax.zoomDelta = -100.0f;
    orbitCtrl.Update(orbitCam, zoomClampMax, 0.016f);
    IX_TEST_CHECK(math::ApproxEqual(orbitCtrl.orbitDistance, 10.0f, 1e-4f));
    IX_TEST_CHECK(math::ApproxEqual(glm::length(orbitCam.GetPosition() - orbitCtrl.orbitTarget), 10.0f, 1e-4f));

    // 3. ECS integration: CameraComponent on Scene entity
    Scene scene{};
    const Entity camEntity = scene.CreateEntity("MainCamera");
    auto&        reg       = scene.GetRegistry();
    auto&        camComp   = reg.emplace<CameraComponent>(camEntity);
    camComp.isPrimary      = true;
    camComp.camera.SetPosition(Vec3{0.0f, 3.0f, 8.0f});
    camComp.camera.LookAt(Vec3{0.0f, 0.0f, 0.0f});

    u32 primaryCount = 0;
    for (const Entity e : reg.view<CameraComponent>()) {
        const auto& cc = reg.get<CameraComponent>(e);
        if (cc.isPrimary) {
            ++primaryCount;
            IX_TEST_CHECK(cc.camera.ComputeFrustum().ContainsPoint(Vec3{0.0f, 0.0f, 0.0f}));
        }
    }
    IX_TEST_CHECK(primaryCount == 1);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Engine 3D Camera, Vulkan Frustum & Controller test suite...");

    TestVulkanProjectionAndBasis();
    TestOrthographicAndValidation();
    TestVulkanFrustumExtraction();
    TestCameraControllerAndEcs();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL CAMERA TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "CAMERA TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
