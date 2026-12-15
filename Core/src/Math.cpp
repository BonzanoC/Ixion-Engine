#include "ixion/core/AABB.h"
#include "ixion/core/MathUtils.h"
#include "ixion/core/Transform.h"

#if defined(_MSC_VER)
    #pragma warning(push)
    #pragma warning(disable : 4201)
#endif

#include <glm/gtc/matrix_transform.hpp>

#if defined(_MSC_VER)
    #pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>

namespace ixion {
namespace math {

Mat4 PerspectiveVulkan(f32 fovYRadians, f32 aspect, f32 zNear, f32 zFar) noexcept {
    Mat4 proj = glm::perspectiveRH_ZO(fovYRadians, aspect, zNear, zFar);
    proj[1][1] *= -1.0f;
    return proj;
}

Mat4 OrthographicVulkan(f32 left, f32 right, f32 bottom, f32 top, f32 zNear, f32 zFar) noexcept {
    Mat4 proj = glm::orthoRH_ZO(left, right, bottom, top, zNear, zFar);
    proj[1][1] *= -1.0f;
    return proj;
}

Mat4 LookAt(const Vec3& eye, const Vec3& target, const Vec3& up) noexcept {
    return glm::lookAtRH(eye, target, up);
}

} // namespace math

Mat4 Transform::ToMatrix() const noexcept {
    const Mat4 t = glm::translate(Mat4(1.0f), position);
    const Mat4 r = glm::mat4_cast(glm::normalize(rotation));
    const Mat4 s = glm::scale(Mat4(1.0f), scale);
    return t * r * s;
}

Vec3 Transform::TransformPoint(const Vec3& point) const noexcept {
    const Vec4 result = ToMatrix() * Vec4(point, 1.0f);
    return Vec3(result);
}

Vec3 Transform::Right() const noexcept {
    return glm::normalize(rotation) * kWorldRight;
}

Vec3 Transform::Up() const noexcept {
    return glm::normalize(rotation) * kWorldUp;
}

Vec3 Transform::Forward() const noexcept {
    return glm::normalize(rotation) * kWorldForward;
}

void Transform::SetEulerRadians(const Vec3& pitchYawRoll) noexcept {
    rotation = glm::normalize(Quat(pitchYawRoll));
}

Vec3 Transform::GetEulerRadians() const noexcept {
    return glm::eulerAngles(glm::normalize(rotation));
}

void AABB::Expand(const Vec3& point) noexcept {
    min.x = std::min(min.x, point.x);
    min.y = std::min(min.y, point.y);
    min.z = std::min(min.z, point.z);

    max.x = std::max(max.x, point.x);
    max.y = std::max(max.y, point.y);
    max.z = std::max(max.z, point.z);
}

void AABB::Expand(const AABB& other) noexcept {
    if (!other.IsValid()) {
        return;
    }
    Expand(other.min);
    Expand(other.max);
}

bool AABB::Contains(const Vec3& point) const noexcept {
    if (!IsValid()) {
        return false;
    }
    return point.x >= min.x && point.x <= max.x &&
           point.y >= min.y && point.y <= max.y &&
           point.z >= min.z && point.z <= max.z;
}

bool AABB::Intersects(const AABB& other) const noexcept {
    if (!IsValid() || !other.IsValid()) {
        return false;
    }
    return (min.x <= other.max.x && max.x >= other.min.x) &&
           (min.y <= other.max.y && max.y >= other.min.y) &&
           (min.z <= other.max.z && max.z >= other.min.z);
}

AABB AABB::TransformBy(const Mat4& matrix) const noexcept {
    if (!IsValid()) {
        return {};
    }

    const Vec3 center  = Center();
    const Vec3 extents = Extents();

    const Vec3 newCenter = Vec3(matrix * Vec4(center, 1.0f));
    const Vec3 newExtents{
        std::fabs(matrix[0][0]) * extents.x + std::fabs(matrix[1][0]) * extents.y + std::fabs(matrix[2][0]) * extents.z,
        std::fabs(matrix[0][1]) * extents.x + std::fabs(matrix[1][1]) * extents.y + std::fabs(matrix[2][1]) * extents.z,
        std::fabs(matrix[0][2]) * extents.x + std::fabs(matrix[1][2]) * extents.y + std::fabs(matrix[2][2]) * extents.z
    };

    AABB result{};
    result.min = newCenter - newExtents;
    result.max = newCenter + newExtents;
    return result;
}

} // namespace ixion