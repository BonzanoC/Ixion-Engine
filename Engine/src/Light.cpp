#include "ixion/engine/Light.h"

#include "ixion/engine/Scene.h"

#include <algorithm>
#include <cmath>

namespace ixion {

namespace {

f32 SanitizeNonNegative(f32 value, f32 fallback) noexcept {
    if (!std::isfinite(value)) {
        return fallback;
    }
    return value < 0.0f ? 0.0f : value;
}

f32 SanitizeRange(f32 value, f32 fallback) noexcept {
    if (!std::isfinite(value)) {
        return fallback;
    }
    return value < 0.01f ? 0.01f : value;
}

Vec3 ExtractSafeEmissionDirection(const Mat4& worldMatrix) noexcept {
    const Vec3 raw = Mat3(worldMatrix) * kWorldForward;
    const f32 lenSq = raw.x * raw.x + raw.y * raw.y + raw.z * raw.z;
    if (!std::isfinite(lenSq) || lenSq <= (kEpsilon * kEpsilon)) {
        return Vec3{0.0f, -1.0f, 0.0f};
    }
    const f32 invLen = 1.0f / std::sqrt(lenSq);
    return Vec3{raw.x * invLen, raw.y * invLen, raw.z * invLen};
}

} // namespace

void LightComponent::Sanitize() noexcept {
    color.x   = SanitizeNonNegative(color.x, 1.0f);
    color.y   = SanitizeNonNegative(color.y, 1.0f);
    color.z   = SanitizeNonNegative(color.z, 1.0f);
    intensity = SanitizeNonNegative(intensity, 1.0f);
    range     = SanitizeRange(range, 10.0f);

    constexpr f32 kMaxInnerCone = kHalfPi - 2.0e-3f;
    constexpr f32 kMinConeGap   = 1.0e-3f;

    if (!std::isfinite(innerConeAngleRadians)) {
        innerConeAngleRadians = math::ToRadians(15.0f);
    }
    innerConeAngleRadians = std::clamp(innerConeAngleRadians, 0.0f, kMaxInnerCone);

    if (!std::isfinite(outerConeAngleRadians)) {
        outerConeAngleRadians = math::ToRadians(30.0f);
    }
    outerConeAngleRadians = std::clamp(outerConeAngleRadians,
                                       innerConeAngleRadians + kMinConeGap,
                                       kHalfPi);
}

u32 CollectSceneLights(const Scene& scene,
                       std::vector<GpuLightData>& outLocalLights,
                       GpuLightData* outPrimaryDirectional,
                       u32 maxLocalLights) noexcept {
    outLocalLights.clear();

    const u32 effectiveCap = std::min(maxLocalLights, kMaxActiveLocalLights);
    bool foundDirectional  = false;

    const auto view = scene.GetRegistry().view<const TransformComponent, const LightComponent>();
    for (const Entity entity : view) {
        const auto& tr    = view.get<const TransformComponent>(entity);
        const auto& light = view.get<const LightComponent>(entity);
        if (!light.enabled) {
            continue;
        }

        LightComponent safe = light;
        safe.Sanitize();
        if (safe.intensity <= 0.0f) {
            continue;
        }

        const Vec3 worldPos{tr.worldMatrix[3].x, tr.worldMatrix[3].y, tr.worldMatrix[3].z};
        const Vec3 worldDir = ExtractSafeEmissionDirection(tr.worldMatrix);

        GpuLightData packed{};
        packed.positionAndRange     = Vec4{worldPos.x, worldPos.y, worldPos.z, safe.range};
        packed.colorAndIntensity    = Vec4{safe.color.x, safe.color.y, safe.color.z, safe.intensity};
        packed.directionAndOuterCos = Vec4{worldDir.x, worldDir.y, worldDir.z, std::cos(safe.outerConeAngleRadians)};
        packed.innerConeCos         = std::cos(safe.innerConeAngleRadians);
        packed.type                 = static_cast<u32>(safe.type);
        packed.flags                = safe.castShadows ? static_cast<u32>(LightFlags::CastShadows) : 0U;
        packed.padding              = 0U;

        if (safe.type == LightType::Directional) {
            if (!foundDirectional) {
                foundDirectional = true;
                if (outPrimaryDirectional != nullptr) {
                    *outPrimaryDirectional = packed;
                }
            }
            continue;
        }

        if (outLocalLights.size() < static_cast<usize>(effectiveCap)) {
            outLocalLights.push_back(packed);
        }
    }

    return static_cast<u32>(outLocalLights.size());
}

} // namespace ixion
