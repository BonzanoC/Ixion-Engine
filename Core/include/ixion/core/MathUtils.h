#pragma once

#include "ixion/core/MathTypes.h"
#include <cmath>

namespace ixion::math {

constexpr f32 ToRadians(f32 degrees) noexcept {
    return degrees * (kPi / 180.0f);
}

constexpr f32 ToDegrees(f32 radians) noexcept {
    return radians * (180.0f / kPi);
}

inline bool ApproxEqual(f32 a, f32 b, f32 eps = kEpsilon) noexcept {
    return std::fabs(a - b) <= eps;
}

inline bool ApproxEqual(const Vec3& a, const Vec3& b, f32 eps = kEpsilon) noexcept {
    return ApproxEqual(a.x, b.x, eps) &&
           ApproxEqual(a.y, b.y, eps) &&
           ApproxEqual(a.z, b.z, eps);
}

inline bool ApproxEqual(const Vec4& a, const Vec4& b, f32 eps = kEpsilon) noexcept {
    return ApproxEqual(a.x, b.x, eps) &&
           ApproxEqual(a.y, b.y, eps) &&
           ApproxEqual(a.z, b.z, eps) &&
           ApproxEqual(a.w, b.w, eps);
}

// Right-handed projections with Vulkan conventions: Z in [0, 1] and Y-down NDC flip.
Mat4 PerspectiveVulkan(f32 fovYRadians, f32 aspect, f32 zNear, f32 zFar) noexcept;
Mat4 OrthographicVulkan(f32 left, f32 right, f32 bottom, f32 top, f32 zNear, f32 zFar) noexcept;
Mat4 LookAt(const Vec3& eye, const Vec3& target, const Vec3& up = kWorldUp) noexcept;

} // namespace ixion::math