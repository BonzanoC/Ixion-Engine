#include "ixion/engine/Camera.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace ixion {
namespace {

bool IsFiniteVec3(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

FrustumPlane NormalizePlane(const Vec4& coeff) noexcept {
    const Vec3 n{coeff.x, coeff.y, coeff.z};
    const f32  len = glm::length(n);
    if (!std::isfinite(len) || len <= kEpsilon) {
        return FrustumPlane{Vec3{0.0f, 1.0f, 0.0f}, 0.0f};
    }
    const f32 invLen = 1.0f / len;
    return FrustumPlane{n * invLen, coeff.w * invLen};
}

} // namespace

// --- FrustumPlane & Frustum ---

f32 FrustumPlane::SignedDistance(const Vec3& point) const noexcept {
    return glm::dot(normal, point) + distance;
}

Frustum Frustum::FromViewProjVulkan(const Mat4& viewProj) noexcept {
    // GLM Mat4 is column-major: M[col][row]
    const Vec4 row0{viewProj[0][0], viewProj[1][0], viewProj[2][0], viewProj[3][0]};
    const Vec4 row1{viewProj[0][1], viewProj[1][1], viewProj[2][1], viewProj[3][1]};
    const Vec4 row2{viewProj[0][2], viewProj[1][2], viewProj[2][2], viewProj[3][2]};
    const Vec4 row3{viewProj[0][3], viewProj[1][3], viewProj[2][3], viewProj[3][3]};

    // Gribb-Hartmann for Vulkan clip space (-w <= x <= w, -w <= y <= w with Y-flip, 0 <= z <= w)
    Frustum frustum{};
    frustum.planes[Left]   = NormalizePlane(row3 + row0);
    frustum.planes[Right]  = NormalizePlane(row3 - row0);
    frustum.planes[Top]    = NormalizePlane(row3 + row1);
    frustum.planes[Bottom] = NormalizePlane(row3 - row1);
    frustum.planes[Near]   = NormalizePlane(row2);
    frustum.planes[Far]    = NormalizePlane(row3 - row2);
    return frustum;
}

bool Frustum::ContainsPoint(const Vec3& point) const noexcept {
    if (!IsFiniteVec3(point)) {
        return false;
    }
    for (const auto& plane : planes) {
        if (plane.SignedDistance(point) < 0.0f) {
            return false;
        }
    }
    return true;
}

bool Frustum::IntersectsAABB(const AABB& box) const noexcept {
    if (!box.IsValid()) {
        return false;
    }
    for (const auto& plane : planes) {
        // Positive vertex (farthest along plane normal)
        const Vec3 pVertex{
            (plane.normal.x >= 0.0f) ? box.max.x : box.min.x,
            (plane.normal.y >= 0.0f) ? box.max.y : box.min.y,
            (plane.normal.z >= 0.0f) ? box.max.z : box.min.z
        };
        if (plane.SignedDistance(pVertex) < 0.0f) {
            return false;
        }
    }
    return true;
}

// --- Camera ---

void Camera::SetPosition(const Vec3& position) noexcept {
    if (!IsFiniteVec3(position)) {
        return;
    }
    m_position = position;
}

void Camera::SetYawPitchRadians(f32 yawRadians, f32 pitchRadians) noexcept {
    if (!std::isfinite(yawRadians) || !std::isfinite(pitchRadians)) {
        return;
    }
    m_yawRadians   = yawRadians;
    m_pitchRadians = std::clamp(pitchRadians, -kMaxPitchRadians, kMaxPitchRadians);
}

void Camera::LookAt(const Vec3& target) noexcept {
    if (!IsFiniteVec3(target)) {
        return;
    }
    const Vec3 delta = target - m_position;
    const f32  dist  = glm::length(delta);
    if (!std::isfinite(dist) || dist <= kEpsilon) {
        return;
    }

    const Vec3 dir   = delta / dist;
    const f32  pitch = std::asin(std::clamp(dir.y, -1.0f, 1.0f));
    const f32  yaw   = std::atan2(dir.x, -dir.z);
    SetYawPitchRadians(yaw, pitch);
}

bool Camera::SetPerspective(f32 fovYRadians, f32 aspect, f32 zNear, f32 zFar) noexcept {
    if (!std::isfinite(fovYRadians) || !std::isfinite(aspect) ||
        !std::isfinite(zNear) || !std::isfinite(zFar)) {
        return false;
    }
    if (fovYRadians <= 0.0f || fovYRadians >= kPi ||
        aspect <= 0.0f || zNear <= 0.0f || zFar <= zNear) {
        return false;
    }

    m_fovYRadians = fovYRadians;
    m_aspectRatio = aspect;
    m_nearPlane   = zNear;
    m_farPlane    = zFar;
    m_projection  = CameraProjection::Perspective;
    return true;
}

bool Camera::SetOrthographic(f32 orthoSize, f32 aspect, f32 zNear, f32 zFar) noexcept {
    if (!std::isfinite(orthoSize) || !std::isfinite(aspect) ||
        !std::isfinite(zNear) || !std::isfinite(zFar)) {
        return false;
    }
    if (orthoSize <= 0.0f || aspect <= 0.0f || zFar <= zNear) {
        return false;
    }

    m_orthoSize   = orthoSize;
    m_aspectRatio = aspect;
    m_nearPlane   = zNear;
    m_farPlane    = zFar;
    m_projection  = CameraProjection::Orthographic;
    return true;
}

bool Camera::SetAspectRatio(f32 aspect) noexcept {
    if (!std::isfinite(aspect) || aspect <= 0.0f) {
        return false;
    }
    m_aspectRatio = aspect;
    return true;
}

Vec3 Camera::GetForward() const noexcept {
    const f32 cosPitch = std::cos(m_pitchRadians);
    const Vec3 fwd{
         std::sin(m_yawRadians) * cosPitch,
         std::sin(m_pitchRadians),
        -std::cos(m_yawRadians) * cosPitch
    };
    return glm::normalize(fwd);
}

Vec3 Camera::GetRight() const noexcept {
    const Vec3 right = glm::cross(GetForward(), kWorldUp);
    const f32  len   = glm::length(right);
    return (len > kEpsilon) ? (right / len) : kWorldRight;
}

Vec3 Camera::GetUp() const noexcept {
    return glm::normalize(glm::cross(GetRight(), GetForward()));
}

Mat4 Camera::GetViewMatrix() const noexcept {
    return math::LookAt(m_position, m_position + GetForward(), GetUp());
}

Mat4 Camera::GetProjectionMatrix() const noexcept {
    if (m_projection == CameraProjection::Orthographic) {
        const f32 halfH = m_orthoSize * 0.5f;
        const f32 halfW = halfH * m_aspectRatio;
        return math::OrthographicVulkan(-halfW, halfW, -halfH, halfH, m_nearPlane, m_farPlane);
    }
    return math::PerspectiveVulkan(m_fovYRadians, m_aspectRatio, m_nearPlane, m_farPlane);
}

Mat4 Camera::GetViewProjectionMatrix() const noexcept {
    return GetProjectionMatrix() * GetViewMatrix();
}

Frustum Camera::ComputeFrustum() const noexcept {
    return Frustum::FromViewProjVulkan(GetViewProjectionMatrix());
}

// --- CameraController ---

void CameraController::Update(Camera& camera, const CameraControlInput& input, f32 dtSeconds) noexcept {
    if (!std::isfinite(dtSeconds) || dtSeconds <= 0.0f) {
        return;
    }
    if (!std::isfinite(input.moveForward) || !std::isfinite(input.moveRight) ||
        !std::isfinite(input.moveUp) || !std::isfinite(input.lookDeltaX) ||
        !std::isfinite(input.lookDeltaY) || !std::isfinite(input.zoomDelta)) {
        return;
    }
    if (!std::isfinite(moveSpeed) || !std::isfinite(sprintMultiplier) ||
        !std::isfinite(lookSensitivity) || !std::isfinite(zoomSpeed) ||
        !IsFiniteVec3(orbitTarget) || !std::isfinite(orbitDistance) ||
        !std::isfinite(minOrbitDistance) || !std::isfinite(maxOrbitDistance)) {
        return;
    }

    if (input.lookActive) {
        const f32 newYaw   = camera.GetYawRadians() + input.lookDeltaX * lookSensitivity;
        const f32 newPitch = camera.GetPitchRadians() - input.lookDeltaY * lookSensitivity;
        camera.SetYawPitchRadians(newYaw, newPitch);
    }

    const f32 speedMult = input.sprint ? sprintMultiplier : 1.0f;

    if (mode == CameraControlMode::FreeFly) {
        const f32 fwdInput   = std::clamp(input.moveForward, -1.0f, 1.0f);
        const f32 rightInput = std::clamp(input.moveRight, -1.0f, 1.0f);
        const f32 upInput    = std::clamp(input.moveUp, -1.0f, 1.0f);

        const f32  step  = moveSpeed * speedMult * dtSeconds;
        const Vec3 delta = camera.GetForward() * (fwdInput * step) +
                           camera.GetRight() * (rightInput * step) +
                           kWorldUp * (upInput * step);
        camera.SetPosition(camera.GetPosition() + delta);
        return;
    }

    // Orbit mode
    const f32 fwdInput = std::clamp(input.moveForward, -1.0f, 1.0f);
    orbitDistance -= input.zoomDelta * zoomSpeed;
    orbitDistance -= fwdInput * moveSpeed * speedMult * dtSeconds;

    const f32 safeMin = std::max(minOrbitDistance, kEpsilon);
    const f32 safeMax = std::max(maxOrbitDistance, safeMin);
    orbitDistance     = std::clamp(orbitDistance, safeMin, safeMax);

    camera.SetPosition(orbitTarget - camera.GetForward() * orbitDistance);
}

} // namespace ixion
