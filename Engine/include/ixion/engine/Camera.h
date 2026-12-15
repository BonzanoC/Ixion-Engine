#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/MathTypes.h"
#include "ixion/core/MathUtils.h"
#include "ixion/core/Types.h"

#include <array>

namespace ixion {

enum class CameraProjection : u8 {
    Perspective = 0,
    Orthographic
};

enum class CameraControlMode : u8 {
    FreeFly = 0,
    Orbit
};

struct FrustumPlane {
    Vec3 normal{0.0f, 1.0f, 0.0f};
    f32  distance = 0.0f; // dot(normal, P) + distance >= 0 means inside

    f32 SignedDistance(const Vec3& point) const noexcept;
};

struct Frustum {
    enum PlaneIndex : usize {
        Left = 0,
        Right,
        Top,
        Bottom,
        Near,
        Far
    };

    std::array<FrustumPlane, 6> planes{};

    static Frustum FromViewProjVulkan(const Mat4& viewProj) noexcept;

    bool ContainsPoint(const Vec3& point) const noexcept;
    bool IntersectsAABB(const AABB& box) const noexcept;
};

class Camera {
public:
    static constexpr f32 kMaxPitchRadians = math::ToRadians(89.0f);

    Camera() = default;

    void SetPosition(const Vec3& position) noexcept;
    void SetYawPitchRadians(f32 yawRadians, f32 pitchRadians) noexcept;
    void LookAt(const Vec3& target) noexcept;

    bool SetPerspective(f32 fovYRadians, f32 aspect, f32 zNear, f32 zFar) noexcept;
    bool SetOrthographic(f32 orthoSize, f32 aspect, f32 zNear, f32 zFar) noexcept;
    bool SetAspectRatio(f32 aspect) noexcept;

    const Vec3&      GetPosition() const noexcept { return m_position; }
    f32              GetYawRadians() const noexcept { return m_yawRadians; }
    f32              GetPitchRadians() const noexcept { return m_pitchRadians; }
    f32              GetFovYRadians() const noexcept { return m_fovYRadians; }
    f32              GetAspectRatio() const noexcept { return m_aspectRatio; }
    f32              GetNearPlane() const noexcept { return m_nearPlane; }
    f32              GetFarPlane() const noexcept { return m_farPlane; }
    f32              GetOrthoSize() const noexcept { return m_orthoSize; }
    CameraProjection GetProjection() const noexcept { return m_projection; }

    Vec3 GetForward() const noexcept;
    Vec3 GetRight() const noexcept;
    Vec3 GetUp() const noexcept;

    Mat4    GetViewMatrix() const noexcept;
    Mat4    GetProjectionMatrix() const noexcept;
    Mat4    GetViewProjectionMatrix() const noexcept;
    Frustum ComputeFrustum() const noexcept;

private:
    Vec3             m_position{0.0f, 1.5f, 4.0f};
    f32              m_yawRadians   = 0.0f; // 0 == looking along -Z (glTF 2.0 basis)
    f32              m_pitchRadians = 0.0f;
    f32              m_fovYRadians  = math::ToRadians(60.0f);
    f32              m_aspectRatio  = 16.0f / 9.0f;
    f32              m_nearPlane    = 0.1f;
    f32              m_farPlane     = 500.0f;
    f32              m_orthoSize    = 5.0f;
    CameraProjection m_projection   = CameraProjection::Perspective;
};

struct CameraComponent {
    Camera camera{};
    bool   isPrimary = true;
};

struct CameraControlInput {
    f32  moveForward = 0.0f; // [-1, 1]
    f32  moveRight   = 0.0f; // [-1, 1]
    f32  moveUp      = 0.0f; // [-1, 1]
    f32  lookDeltaX  = 0.0f; // Pixels or drag units
    f32  lookDeltaY  = 0.0f;
    f32  zoomDelta   = 0.0f;
    bool lookActive  = false;
    bool sprint      = false;
};

class CameraController {
public:
    CameraControlMode mode             = CameraControlMode::FreeFly;
    f32               moveSpeed        = 5.0f;
    f32               sprintMultiplier = 2.5f;
    f32               lookSensitivity  = 0.003f;
    f32               zoomSpeed        = 1.0f;
    Vec3              orbitTarget{0.0f, 0.0f, 0.0f};
    f32               orbitDistance    = 4.0f;
    f32               minOrbitDistance = 0.5f;
    f32               maxOrbitDistance = 200.0f;

    void Update(Camera& camera, const CameraControlInput& input, f32 dtSeconds) noexcept;
};

} // namespace ixion
