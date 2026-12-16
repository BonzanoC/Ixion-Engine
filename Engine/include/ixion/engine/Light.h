#pragma once

#include "ixion/core/MathTypes.h"
#include "ixion/core/MathUtils.h"
#include "ixion/core/Types.h"

#include <vector>

namespace ixion {

class Scene;

constexpr u32 kMaxActiveLocalLights = 1024U;

enum class LightType : u32 {
    Directional = 0,
    Point       = 1,
    Spot        = 2
};

enum class LightFlags : u32 {
    None        = 0,
    CastShadows = 1U << 0
};

constexpr LightFlags operator|(LightFlags a, LightFlags b) noexcept {
    return static_cast<LightFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr LightFlags operator&(LightFlags a, LightFlags b) noexcept {
    return static_cast<LightFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(LightFlags mask, LightFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

struct LightComponent {
    LightType type                  = LightType::Point;
    Vec3      color{1.0f, 1.0f, 1.0f}; // Linear RGB
    f32       intensity             = 1.0f;
    f32       range                 = 10.0f;
    f32       innerConeAngleRadians = math::ToRadians(15.0f);
    f32       outerConeAngleRadians = math::ToRadians(30.0f);
    bool      castShadows           = false;
    bool      enabled               = true;

    void Sanitize() noexcept;
};

struct alignas(16) GpuLightData {
    Vec4 positionAndRange{0.0f, 0.0f, 0.0f, 10.0f};       // offset 0: xyz world pos, w = range
    Vec4 colorAndIntensity{1.0f, 1.0f, 1.0f, 1.0f};       // offset 16: rgb linear color, w = intensity
    Vec4 directionAndOuterCos{0.0f, -1.0f, 0.0f, 0.8660254f}; // offset 32: xyz unit emission dir, w = cos(outerCone)
    f32  innerConeCos = 0.9659258f;                       // offset 48
    u32  type         = static_cast<u32>(LightType::Point); // offset 52
    u32  flags        = 0U;                               // offset 56
    u32  padding      = 0U;                               // offset 60
};

static_assert(sizeof(GpuLightData) == 64 && alignof(GpuLightData) == 16,
              "Unexpected GpuLightData layout");

u32 CollectSceneLights(const Scene& scene,
                       std::vector<GpuLightData>& outLocalLights,
                       GpuLightData* outPrimaryDirectional = nullptr,
                       u32 maxLocalLights = kMaxActiveLocalLights) noexcept;

} // namespace ixion
