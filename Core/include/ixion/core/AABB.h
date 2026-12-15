#pragma once

#include "ixion/core/MathTypes.h"
#include <limits>

namespace ixion {

struct AABB {
    Vec3 min{
         std::numeric_limits<f32>::max(),
         std::numeric_limits<f32>::max(),
         std::numeric_limits<f32>::max()
    };
    Vec3 max{
        -std::numeric_limits<f32>::max(),
        -std::numeric_limits<f32>::max(),
        -std::numeric_limits<f32>::max()
    };

    bool IsValid() const noexcept {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    void Expand(const Vec3& point) noexcept;
    void Expand(const AABB& other) noexcept;

    Vec3 Center() const noexcept { return (min + max) * 0.5f; }
    Vec3 Extents() const noexcept { return (max - min) * 0.5f; }
    Vec3 Size() const noexcept { return max - min; }

    bool Contains(const Vec3& point) const noexcept;
    bool Intersects(const AABB& other) const noexcept;
    AABB TransformBy(const Mat4& matrix) const noexcept;
};

static_assert(sizeof(AABB) == 24 && alignof(AABB) == 4, "Unexpected AABB layout");

} // namespace ixion