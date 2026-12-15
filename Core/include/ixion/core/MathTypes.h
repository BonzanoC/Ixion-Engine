#pragma once

#include "ixion/core/Types.h"

#if defined(_MSC_VER)
    #pragma warning(push)
    #pragma warning(disable : 4201) // nameless struct/union in GLM
#endif

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/gtc/quaternion.hpp>

#if defined(_MSC_VER)
    #pragma warning(pop)
#endif

namespace ixion {

using Vec2  = glm::vec2;
using Vec3  = glm::vec3;
using Vec4  = glm::vec4;

using IVec2 = glm::ivec2;
using IVec3 = glm::ivec3;
using IVec4 = glm::ivec4;

using UVec2 = glm::uvec2;
using UVec3 = glm::uvec3;
using UVec4 = glm::uvec4;

using Mat3  = glm::mat3;
using Mat4  = glm::mat4;
using Quat  = glm::quat;

constexpr f32 kPi      = 3.14159265358979323846f;
constexpr f32 kTwoPi   = 6.28318530717958647692f;
constexpr f32 kHalfPi  = 1.57079632679489661923f;
constexpr f32 kEpsilon = 1e-5f;

// Right-handed glTF 2.0 world basis (+X right, +Y up, -Z forward)
constexpr Vec3 kWorldRight{1.0f, 0.0f, 0.0f};
constexpr Vec3 kWorldUp{0.0f, 1.0f, 0.0f};
constexpr Vec3 kWorldForward{0.0f, 0.0f, -1.0f};

// Cross-platform ABI guards (x86_64 <-> aarch64)
static_assert(sizeof(Vec2) == 8  && alignof(Vec2) == 4, "Unexpected Vec2 layout");
static_assert(sizeof(Vec3) == 12 && alignof(Vec3) == 4, "Unexpected Vec3 layout");
static_assert(sizeof(Vec4) == 16 && alignof(Vec4) == 4, "Unexpected Vec4 layout");
static_assert(sizeof(Quat) == 16 && alignof(Quat) == 4, "Unexpected Quat layout");
static_assert(sizeof(Mat4) == 64 && alignof(Mat4) == 4, "Unexpected Mat4 layout");

} // namespace ixion