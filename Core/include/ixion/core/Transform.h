#pragma once

#include "ixion/core/MathTypes.h"

namespace ixion {

struct Transform {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; // Identity quaternion (w, x, y, z)
    Vec3 scale{1.0f, 1.0f, 1.0f};

    Mat4 ToMatrix() const noexcept;
    Vec3 TransformPoint(const Vec3& point) const noexcept;

    Vec3 Right() const noexcept;
    Vec3 Up() const noexcept;
    Vec3 Forward() const noexcept;

    void SetEulerRadians(const Vec3& pitchYawRoll) noexcept;
    Vec3 GetEulerRadians() const noexcept;
};

static_assert(sizeof(Transform) == 40 && alignof(Transform) == 4, "Unexpected Transform layout");

} // namespace ixion