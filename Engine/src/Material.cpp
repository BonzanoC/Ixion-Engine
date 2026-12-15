#include "ixion/engine/Material.h"
#include "ixion/engine/Camera.h"

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace ixion {
namespace {

f32 SanitizeClamped(f32 value, f32 minVal, f32 maxVal, f32 fallback) noexcept {
    if (!std::isfinite(value)) {
        return fallback;
    }
    return std::clamp(value, minVal, maxVal);
}

f32 SanitizeNonNegative(f32 value, f32 fallback) noexcept {
    if (!std::isfinite(value)) {
        return fallback;
    }
    return std::max(value, 0.0f);
}

} // namespace

void MaterialData::Sanitize() noexcept {
    baseColorFactor.x = SanitizeClamped(baseColorFactor.x, 0.0f, 1.0f, 1.0f);
    baseColorFactor.y = SanitizeClamped(baseColorFactor.y, 0.0f, 1.0f, 1.0f);
    baseColorFactor.z = SanitizeClamped(baseColorFactor.z, 0.0f, 1.0f, 1.0f);
    baseColorFactor.w = SanitizeClamped(baseColorFactor.w, 0.0f, 1.0f, 1.0f);

    emissiveFactor.x  = SanitizeNonNegative(emissiveFactor.x, 0.0f);
    emissiveFactor.y  = SanitizeNonNegative(emissiveFactor.y, 0.0f);
    emissiveFactor.z  = SanitizeNonNegative(emissiveFactor.z, 0.0f);

    metallicFactor    = SanitizeClamped(metallicFactor, 0.0f, 1.0f, 0.0f);
    roughnessFactor   = SanitizeClamped(roughnessFactor, kMinMaterialRoughness, 1.0f, 0.5f);
    alphaCutoff       = SanitizeClamped(alphaCutoff, 0.0f, 1.0f, 0.5f);
}

MaterialUniformData PackMaterialUniform(const MaterialData& material,
                                        MaterialFlags boundTextures) noexcept {
    MaterialData clean = material;
    clean.Sanitize();

    MaterialFlags flags = boundTextures;
    if (clean.doubleSided) {
        flags = flags | MaterialFlags::DoubleSided;
    }
    if (clean.alphaMode == MaterialAlphaMode::Mask) {
        flags = flags | MaterialFlags::AlphaMask;
    }
    if (clean.debugLambert) {
        flags = flags | MaterialFlags::DebugLambert;
    }

    MaterialUniformData gpu{};
    gpu.baseColorFactor = clean.baseColorFactor;
    gpu.emissiveFactor  = Vec4{clean.emissiveFactor.x, clean.emissiveFactor.y, clean.emissiveFactor.z, 0.0f};
    gpu.metallicFactor  = clean.metallicFactor;
    gpu.roughnessFactor = clean.roughnessFactor;
    gpu.alphaCutoff     = clean.alphaCutoff;
    gpu.flags           = static_cast<u32>(flags);
    return gpu;
}

SceneUniformData BuildSceneUniform(const Camera& camera,
                                   const Vec3& sunDir,
                                   const Vec3& sunColor,
                                   f32 sunIntensity,
                                   f32 ambientStrength,
                                   f32 timeSeconds) noexcept {
    SceneUniformData scene{};
    scene.view     = camera.GetViewMatrix();
    scene.proj     = camera.GetProjectionMatrix();
    scene.viewProj = scene.proj * scene.view;

    const Vec3& camPos = camera.GetPosition();
    const f32   safeTime = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
    scene.cameraPosition = Vec4{camPos.x, camPos.y, camPos.z, safeTime};

    Vec3 normalizedSun{0.0f, 1.0f, 0.0f};
    if (std::isfinite(sunDir.x) && std::isfinite(sunDir.y) && std::isfinite(sunDir.z)) {
        const f32 len = glm::length(sunDir);
        if (std::isfinite(len) && len > kEpsilon) {
            normalizedSun = sunDir / len;
        }
    }
    scene.sunDirection = Vec4{
        normalizedSun.x,
        normalizedSun.y,
        normalizedSun.z,
        SanitizeNonNegative(sunIntensity, 1.0f)
    };

    scene.sunColor = Vec4{
        SanitizeNonNegative(sunColor.x, 1.0f),
        SanitizeNonNegative(sunColor.y, 1.0f),
        SanitizeNonNegative(sunColor.z, 1.0f),
        SanitizeNonNegative(ambientStrength, 0.15f)
    };

    return scene;
}

ObjectPushConstants BuildObjectPushConstants(const Mat4& worldMatrix) noexcept {
    ObjectPushConstants push{};
    push.model        = worldMatrix;
    push.normalMatrix = Mat4(1.0f);

    const Mat3 upper(worldMatrix);
    const f32  det = glm::determinant(upper);
    if (std::isfinite(det) && std::fabs(det) > 1e-8f) {
        const Mat3 normalMat3 = glm::transpose(glm::inverse(upper));
        push.normalMatrix     = Mat4(normalMat3);
    }
    return push;
}

ImageData CreateSolidColorImage(u8 r, u8 g, u8 b, u8 a) noexcept {
    ImageData img{};
    try {
        img.width    = 1;
        img.height   = 1;
        img.channels = 4;
        img.pixels   = {r, g, b, a};
    } catch (...) {
        return ImageData{};
    }
    return img;
}

ImageData CreateDefaultWhiteImage() noexcept {
    return CreateSolidColorImage(255U, 255U, 255U, 255U);
}

ImageData CreateDefaultFlatNormalImage() noexcept {
    return CreateSolidColorImage(128U, 128U, 255U, 255U);
}

ImageData CreateDefaultMetallicRoughnessImage() noexcept {
    return CreateSolidColorImage(255U, 255U, 255U, 255U);
}

ImageData CreateCheckerboardImage(u32 width, u32 height, u32 cellSize) noexcept {
    if (width == 0U || height == 0U || cellSize == 0U) {
        return ImageData{};
    }

    const u64 pixelCount = static_cast<u64>(width) * static_cast<u64>(height);
    if (pixelCount > (static_cast<u64>(std::numeric_limits<usize>::max()) / 4ULL)) {
        return ImageData{};
    }

    ImageData img{};
    try {
        img.width    = width;
        img.height   = height;
        img.channels = 4U;
        img.pixels.resize(static_cast<usize>(pixelCount) * 4ULL);

        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                const bool  isLight = (((x / cellSize) + (y / cellSize)) % 2U) == 0U;
                const u8    value   = isLight ? 235U : 50U;
                const usize offset  = (static_cast<usize>(y) * width + x) * 4ULL;
                img.pixels[offset + 0U] = value;
                img.pixels[offset + 1U] = value;
                img.pixels[offset + 2U] = value;
                img.pixels[offset + 3U] = 255U;
            }
        }
    } catch (...) {
        return ImageData{};
    }
    return img;
}

} // namespace ixion
