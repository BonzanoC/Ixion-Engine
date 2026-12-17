#pragma once

#include "ixion/core/Types.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/PakFormat.h"

#include <string>
#include <vector>

namespace ixion::tools {

enum class BakeTargetProfile : u8 {
    RawRgba8 = 0,
    DesktopX64_BC7,
    EmbeddedArm64_ASTC
};

enum class AstcBlockSize : u8 {
    Block4x4 = 0,
    Block6x6,
    Block8x8
};

enum class TextureSemantic : u8 {
    BaseColorSrgb = 0,
    EmissiveSrgb,
    NormalUnorm,
    OrmUnorm,
    GenericUnorm
};

struct TextureBakeOptions {
    BakeTargetProfile target          = BakeTargetProfile::DesktopX64_BC7;
    AstcBlockSize     astcBlock       = AstcBlockSize::Block4x4;
    TextureSemantic   semantic        = TextureSemantic::BaseColorSrgb;
    u32               maxDimension    = 2048U;
    bool              generateMipmaps = true;
    bool              fastQuality     = true;
};

// Combines occlusion (R) and glTF metallicRoughness (G=Roughness, B=Metallic) into ORM RGBA8 (A=255).
ImageData PackOrmTexture(const ImageData* occlusionImage,
                         const ImageData* metallicRoughnessImage,
                         f32 defaultRoughness = 1.0f,
                         f32 defaultMetallic = 0.0f) noexcept;

// Generates mip chain in proper linear space (IEC 61966-2-1 for sRGB) or unit-normal renormalization.
std::vector<ImageData> GenerateMipChain(const ImageData& baseImage,
                                        bool isSrgb,
                                        u32 maxDimension = 4096U,
                                        bool isNormalMap = false) noexcept;

bool BakeImageToIxTexBlob(const ImageData& image,
                          const TextureBakeOptions& options,
                          std::vector<u8>& outIxTexBlob,
                          std::string* outError = nullptr) noexcept;

constexpr const char* ToString(BakeTargetProfile profile) noexcept {
    switch (profile) {
        case BakeTargetProfile::RawRgba8:           return "raw";
        case BakeTargetProfile::DesktopX64_BC7:     return "desktop-x64";
        case BakeTargetProfile::EmbeddedArm64_ASTC: return "embedded-arm64";
    }
    return "unknown";
}

constexpr const char* ToString(AstcBlockSize blockSize) noexcept {
    switch (blockSize) {
        case AstcBlockSize::Block4x4: return "4x4";
        case AstcBlockSize::Block6x6: return "6x6";
        case AstcBlockSize::Block8x8: return "8x8";
    }
    return "4x4";
}

} // namespace ixion::tools
