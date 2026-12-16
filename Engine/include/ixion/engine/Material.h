#pragma once

#include "ixion/core/MathTypes.h"
#include "ixion/core/Types.h"
#include "ixion/engine/MeshData.h"

#include <string>

namespace ixion {

class Camera;

enum class MaterialAlphaMode : u8 {
    Opaque = 0,
    Mask,
    Blend
};

enum class MaterialFlags : u32 {
    None                    = 0,
    HasBaseColorMap         = 1U << 0,
    HasNormalMap            = 1U << 1,
    HasMetallicRoughnessMap = 1U << 2,
    HasEmissiveMap          = 1U << 3,
    DoubleSided             = 1U << 4,
    AlphaMask               = 1U << 5,
    DebugLambert            = 1U << 6,
    HasOcclusionMap         = 1U << 7
};

constexpr MaterialFlags operator|(MaterialFlags a, MaterialFlags b) noexcept {
    return static_cast<MaterialFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr MaterialFlags operator&(MaterialFlags a, MaterialFlags b) noexcept {
    return static_cast<MaterialFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(MaterialFlags mask, MaterialFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

constexpr f32 kMinMaterialRoughness = 0.04f;

struct MaterialData {
    std::string       name{"DefaultMaterial"};
    Vec4              baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    Vec3              emissiveFactor{0.0f, 0.0f, 0.0f};
    f32               metallicFactor  = 0.0f;
    f32               roughnessFactor = 0.5f;
    f32               alphaCutoff     = 0.5f;
    MaterialAlphaMode alphaMode       = MaterialAlphaMode::Opaque;
    bool              doubleSided     = false;
    bool              debugLambert    = false;

    std::string baseColorTexturePath{};
    std::string normalTexturePath{};
    std::string metallicRoughnessTexturePath{};
    std::string emissiveTexturePath{};

    u32 baseColorTextureId         = 0;
    u32 normalTextureId            = 0;
    u32 metallicRoughnessTextureId = 0;
    u32 emissiveTextureId          = 0;

    f32         occlusionStrength  = 1.0f;
    std::string occlusionTexturePath{};
    u32         occlusionTextureId = 0;

    void Sanitize() noexcept;
};

struct alignas(16) SceneUniformData {
    Mat4 view{1.0f};                                 // offset 0
    Mat4 proj{1.0f};                                 // offset 64
    Mat4 viewProj{1.0f};                             // offset 128
    Vec4 cameraPosition{0.0f, 0.0f, 0.0f, 0.0f};     // xyz = world pos, w = timeSeconds (offset 192)
    Vec4 sunDirection{0.4f, 0.8f, 0.4f, 1.0f};       // xyz = normalized dir toward light, w = intensity (offset 208)
    Vec4 sunColor{1.0f, 0.98f, 0.95f, 0.15f};        // xyz = linear color, w = ambientStrength (offset 224)
};

static_assert(sizeof(SceneUniformData) == 240 && alignof(SceneUniformData) == 16,
              "Unexpected SceneUniformData std140 ABI layout");

struct alignas(16) MaterialUniformData {
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f}; // offset 0
    Vec4 emissiveFactor{0.0f, 0.0f, 0.0f, 0.0f};  // offset 16
    f32  metallicFactor  = 0.0f;                  // offset 32
    f32  roughnessFactor = 0.5f;                  // offset 36
    f32  alphaCutoff     = 0.5f;                  // offset 40
    u32  flags           = 0U;                    // offset 44
};

static_assert(sizeof(MaterialUniformData) == 48 && alignof(MaterialUniformData) == 16,
              "Unexpected MaterialUniformData std140 ABI layout");

struct alignas(16) ObjectPushConstants {
    Mat4 model{1.0f};        // offset 0
    Mat4 normalMatrix{1.0f}; // offset 64
};

static_assert(sizeof(ObjectPushConstants) == 128 && alignof(ObjectPushConstants) == 16,
              "Unexpected ObjectPushConstants ABI layout");

MaterialUniformData PackMaterialUniform(const MaterialData& material,
                                        MaterialFlags boundTextures = MaterialFlags::None) noexcept;

SceneUniformData BuildSceneUniform(const Camera& camera,
                                   const Vec3& sunDir,
                                   const Vec3& sunColor,
                                   f32 sunIntensity,
                                   f32 ambientStrength,
                                   f32 timeSeconds = 0.0f) noexcept;

ObjectPushConstants BuildObjectPushConstants(const Mat4& worldMatrix) noexcept;

ImageData CreateSolidColorImage(u8 r, u8 g, u8 b, u8 a) noexcept;
ImageData CreateDefaultWhiteImage() noexcept;
ImageData CreateDefaultFlatNormalImage() noexcept;
ImageData CreateDefaultMetallicRoughnessImage() noexcept;
ImageData    CreateCheckerboardImage(u32 width, u32 height, u32 cellSize) noexcept;
HdrImageData CreateProceduralSkyHdrImage(u32 width = 256,
                                         u32 height = 128,
                                         const Vec3& sunDirection = {0.4f, 0.8f, 0.4f}) noexcept;

} // namespace ixion
