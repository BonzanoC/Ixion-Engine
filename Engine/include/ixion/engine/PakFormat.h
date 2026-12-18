#pragma once

#include "ixion/core/Types.h"

#include <string_view>
#include <type_traits>

namespace ixion {

constexpr u32 kIxPakMagic         = 0x4B505849U; // "IXPK" little-endian
constexpr u32 kIxMeshMagic        = 0x534D5849U; // "IXMS" little-endian
constexpr u32 kIxTexMagic         = 0x58545849U; // "IXTX" little-endian
constexpr u32 kIxPakFormatVersion = 1U;
inline constexpr u32 kIxMeshFormatVersionV1 = 1U;
inline constexpr u32 kIxMeshFormatVersionV2 = 2U;
constexpr u32 kIxPakDataAlignment = 16U;
constexpr u32 kMaxBakedTextureMips = 16U;

enum class IxMeshFlags : u32 {
    None               = 0U,
    HasMeshletsAndLods = 1U << 0
};

constexpr IxMeshFlags operator|(IxMeshFlags a, IxMeshFlags b) noexcept {
    return static_cast<IxMeshFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr IxMeshFlags operator&(IxMeshFlags a, IxMeshFlags b) noexcept {
    return static_cast<IxMeshFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(IxMeshFlags mask, IxMeshFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

enum class IxPakAssetType : u32 {
    Raw      = 0U,
    Mesh     = 1U,
    Texture  = 2U,
    Scene    = 3U,
    Manifest = 4U
};

enum class IxTexPixelFormat : u32 {
    Unknown       = 0U,
    RGBA8_SRGB    = 1U,
    RGBA8_UNORM   = 2U,
    BC7_SRGB      = 3U,
    BC7_UNORM     = 4U,
    ASTC_4x4_SRGB = 5U,
    ASTC_4x4_UNORM = 6U,
    ASTC_6x6_SRGB = 7U,
    ASTC_6x6_UNORM = 8U,
    ASTC_8x8_SRGB = 9U,
    ASTC_8x8_UNORM = 10U
};

enum class IxTexFlags : u32 {
    None        = 0U,
    IsSrgb      = 1U << 0,
    IsNormalMap = 1U << 1,
    IsOrmPacked = 1U << 2
};

constexpr IxTexFlags operator|(IxTexFlags a, IxTexFlags b) noexcept {
    return static_cast<IxTexFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr IxTexFlags operator&(IxTexFlags a, IxTexFlags b) noexcept {
    return static_cast<IxTexFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(IxTexFlags mask, IxTexFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

struct IxPakHeader {
    u32 magic             = kIxPakMagic;
    u32 version           = kIxPakFormatVersion;
    u32 entryCount        = 0U;
    u32 flags             = 0U; // Reserved for optional future compression flags (0 = Raw mmap)
    u64 tableOffset       = 0ULL;
    u64 stringTableOffset = 0ULL;
};

static_assert(sizeof(IxPakHeader) == 32 && alignof(IxPakHeader) == 8,
              "Unexpected IxPakHeader cross-platform ABI layout");

struct IxPakEntry {
    u64 pathHash   = 0ULL;
    u64 dataOffset = 0ULL;
    u64 dataSize   = 0ULL;
    u32 pathOffset = 0U;
    u32 pathLength = 0U;
    u32 assetType  = static_cast<u32>(IxPakAssetType::Raw);
    u32 flags      = 0U;
};

static_assert(sizeof(IxPakEntry) == 40 && alignof(IxPakEntry) == 8,
              "Unexpected IxPakEntry cross-platform ABI layout");

struct IxMeshHeader {
    u32 magic        = kIxMeshMagic;
    u32 version      = kIxPakFormatVersion;
    u32 vertexCount  = 0U;
    u32 indexCount   = 0U;
    u32 vertexStride = 0U;
    u32 indexType    = 0U; // 0 = u32
    f32 boundsMin[3]{0.0f, 0.0f, 0.0f};
    f32 boundsMax[3]{0.0f, 0.0f, 0.0f};
    u32 flags        = 0U;
    u32 reserved[3]{0U, 0U, 0U};
};

static_assert(sizeof(IxMeshHeader) == 64 && alignof(IxMeshHeader) == 4,
              "Unexpected IxMeshHeader cross-platform ABI layout");

// Extended header located immediately at offset 64 after IxMeshHeader when header.version == 2.
// Combined header size is 128 B (exact multiple of 16 B for zero-copy mmap alignment).
struct IxMeshV2ExtHeader {
    u32 lodCount                 = 0U; // 1 .. kMaxMeshLodLevels
    u32 meshletCount             = 0U;
    u32 meshletVertexCount       = 0U;
    u32 meshletTriangleByteCount = 0U; // Always multiple of 4
    u32 vertexDataOffset         = 0U; // Relative to .ixmesh blob start, multiple of 16
    u32 indexDataOffset          = 0U; // Expanded u32 indices (LOD -> Meshlet -> Triangle), multiple of 16
    u32 lodTableOffset           = 0U; // MeshLodLevel[lodCount], multiple of 16
    u32 meshletTableOffset       = 0U; // MeshletDescriptor[meshletCount], multiple of 16
    u32 meshletVertexOffset      = 0U; // u32[meshletVertexCount], multiple of 16
    u32 meshletTriangleOffset    = 0U; // u8[meshletTriangleByteCount], multiple of 16
    f32 boundingSphere[4]{0.0f, 0.0f, 0.0f, 0.0f}; // xyz = local center, w = radius
    u32 reserved[2]{0U, 0U};
};

static_assert(std::is_standard_layout_v<IxMeshV2ExtHeader>,
              "IxMeshV2ExtHeader must be standard-layout");
static_assert(std::is_trivially_copyable_v<IxMeshV2ExtHeader>,
              "IxMeshV2ExtHeader must be trivially copyable");
static_assert(sizeof(IxMeshV2ExtHeader) == 64 && alignof(IxMeshV2ExtHeader) == 4,
              "Unexpected IxMeshV2ExtHeader cross-platform ABI layout");
static_assert(sizeof(IxMeshHeader) + sizeof(IxMeshV2ExtHeader) == 128,
              "Combined IxMeshHeader + IxMeshV2ExtHeader must be 128 bytes (16-byte aligned)");

struct IxTexHeader {
    u32 magic       = kIxTexMagic;
    u32 version     = kIxPakFormatVersion;
    u32 width       = 0U;
    u32 height      = 0U;
    u32 mipCount    = 0U;
    u32 pixelFormat = static_cast<u32>(IxTexPixelFormat::Unknown);
    u32 flags       = 0U;
    u32 reserved    = 0U;
};

static_assert(sizeof(IxTexHeader) == 32 && alignof(IxTexHeader) == 4,
              "Unexpected IxTexHeader cross-platform ABI layout");

struct IxTexMipDesc {
    u32 width      = 0U;
    u32 height     = 0U;
    u32 dataOffset = 0U; // Relative to start of .ixtex blob (aligned to 16 B)
    u32 dataSize   = 0U;
    u32 rowPitch   = 0U;
    u32 reserved   = 0U;
};

static_assert(sizeof(IxTexMipDesc) == 24 && alignof(IxTexMipDesc) == 4,
              "Unexpected IxTexMipDesc cross-platform ABI layout");

// FNV-1a 64-bit hash normalizing '\\' -> '/'
constexpr u64 HashPakPath(std::string_view logicalPath) noexcept {
    constexpr u64 kOffsetBasis = 14695981039346656037ULL;
    constexpr u64 kPrime       = 1099511628211ULL;

    u64 hash = kOffsetBasis;
    for (const char rawCh : logicalPath) {
        const char ch = (rawCh == '\\') ? '/' : rawCh;
        hash ^= static_cast<u8>(ch);
        hash *= kPrime;
    }
    return hash;
}

constexpr const char* ToString(IxPakAssetType type) noexcept {
    switch (type) {
        case IxPakAssetType::Raw:      return "Raw";
        case IxPakAssetType::Mesh:     return "Mesh";
        case IxPakAssetType::Texture:  return "Texture";
        case IxPakAssetType::Scene:    return "Scene";
        case IxPakAssetType::Manifest: return "Manifest";
    }
    return "Unknown";
}

constexpr const char* ToString(IxTexPixelFormat format) noexcept {
    switch (format) {
        case IxTexPixelFormat::RGBA8_SRGB:     return "RGBA8_SRGB";
        case IxTexPixelFormat::RGBA8_UNORM:    return "RGBA8_UNORM";
        case IxTexPixelFormat::BC7_SRGB:       return "BC7_SRGB";
        case IxTexPixelFormat::BC7_UNORM:      return "BC7_UNORM";
        case IxTexPixelFormat::ASTC_4x4_SRGB:  return "ASTC_4x4_SRGB";
        case IxTexPixelFormat::ASTC_4x4_UNORM: return "ASTC_4x4_UNORM";
        case IxTexPixelFormat::ASTC_6x6_SRGB:  return "ASTC_6x6_SRGB";
        case IxTexPixelFormat::ASTC_6x6_UNORM: return "ASTC_6x6_UNORM";
        case IxTexPixelFormat::ASTC_8x8_SRGB:  return "ASTC_8x8_SRGB";
        case IxTexPixelFormat::ASTC_8x8_UNORM: return "ASTC_8x8_UNORM";
        case IxTexPixelFormat::Unknown:        return "Unknown";
    }
    return "Unknown";
}

} // namespace ixion
