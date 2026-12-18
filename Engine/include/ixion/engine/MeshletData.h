#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/MathTypes.h"
#include "ixion/core/Types.h"
#include "ixion/engine/MeshData.h"

#include <array>
#include <cstddef>
#include <string>
#include <type_traits>
#include <vector>

namespace ixion {

inline constexpr u32 kMaxMeshletVertices  = 64U;
inline constexpr u32 kMaxMeshletTriangles = 124U;
inline constexpr u32 kMaxMeshLodLevels    = 4U;

// Portable std430-compatible GPU meshlet descriptor (64 bytes, 16-byte aligned).
struct alignas(16) MeshletDescriptor {
    u32  vertexOffset   = 0U; // Starting index in OptimizedMeshData::meshletVertices
    u32  triangleOffset = 0U; // Byte offset in OptimizedMeshData::meshletTriangles (always multiple of 4)
    u32  vertexCount    = 0U; // Number of local vertices (<= kMaxMeshletVertices)
    u32  triangleCount  = 0U; // Number of local triangles (<= kMaxMeshletTriangles)
    Vec4 boundingSphere{0.0f, 0.0f, 0.0f, 0.0f};    // xyz = local center, w = radius
    Vec4 coneApexAndCutoff{0.0f, 0.0f, 0.0f, 1.0f}; // xyz = cone apex, w = cone cutoff (1.0f = degenerate / no backface cull)
    Vec4 coneAxisAndPad{0.0f, 0.0f, 0.0f, 0.0f};    // xyz = normalized cone axis, w = 0.0f
};

static_assert(std::is_standard_layout_v<MeshletDescriptor>,
              "MeshletDescriptor must be standard-layout for std430 SSBO interop");
static_assert(std::is_trivially_copyable_v<MeshletDescriptor>,
              "MeshletDescriptor must be trivially copyable for GPU upload");
static_assert(sizeof(MeshletDescriptor) == 64 && alignof(MeshletDescriptor) == 16,
              "Unexpected MeshletDescriptor ABI layout");
static_assert(offsetof(MeshletDescriptor, vertexOffset) == 0,
              "MeshletDescriptor::vertexOffset must be at offset 0");
static_assert(offsetof(MeshletDescriptor, triangleOffset) == 4,
              "MeshletDescriptor::triangleOffset must be at offset 4");
static_assert(offsetof(MeshletDescriptor, vertexCount) == 8,
              "MeshletDescriptor::vertexCount must be at offset 8");
static_assert(offsetof(MeshletDescriptor, triangleCount) == 12,
              "MeshletDescriptor::triangleCount must be at offset 12");
static_assert(offsetof(MeshletDescriptor, boundingSphere) == 16,
              "MeshletDescriptor::boundingSphere must be at offset 16");
static_assert(offsetof(MeshletDescriptor, coneApexAndCutoff) == 32,
              "MeshletDescriptor::coneApexAndCutoff must be at offset 32");
static_assert(offsetof(MeshletDescriptor, coneAxisAndPad) == 48,
              "MeshletDescriptor::coneAxisAndPad must be at offset 48");

// Discrete LOD descriptor (24 bytes, POD).
struct MeshLodLevel {
    u32 indexOffset   = 0U;   // Starting index offset in OptimizedMeshData::lodIndices
    u32 indexCount    = 0U;   // Number of indices (always multiple of 3)
    u32 meshletOffset = 0U;   // Starting index in OptimizedMeshData::meshlets
    u32 meshletCount  = 0U;   // Number of meshlets belonging to this LOD
    f32 screenError   = 0.0f; // Geometric error in local space units (0.0f in LOD0, monotonic non-decreasing)
    u32 reserved      = 0U;   // Reserved for future flags/padding
};

static_assert(std::is_standard_layout_v<MeshLodLevel>,
              "MeshLodLevel must be standard-layout");
static_assert(std::is_trivially_copyable_v<MeshLodLevel>,
              "MeshLodLevel must be trivially copyable");
static_assert(sizeof(MeshLodLevel) == 24 && alignof(MeshLodLevel) == 4,
              "Unexpected MeshLodLevel ABI layout");
static_assert(offsetof(MeshLodLevel, indexOffset) == 0,
              "MeshLodLevel::indexOffset must be at offset 0");
static_assert(offsetof(MeshLodLevel, indexCount) == 4,
              "MeshLodLevel::indexCount must be at offset 4");
static_assert(offsetof(MeshLodLevel, meshletOffset) == 8,
              "MeshLodLevel::meshletOffset must be at offset 8");
static_assert(offsetof(MeshLodLevel, meshletCount) == 12,
              "MeshLodLevel::meshletCount must be at offset 12");
static_assert(offsetof(MeshLodLevel, screenError) == 16,
              "MeshLodLevel::screenError must be at offset 16");
static_assert(offsetof(MeshLodLevel, reserved) == 20,
              "MeshLodLevel::reserved must be at offset 20");

struct MeshOptimizeOptions {
    u32                                maxVerticesPerMeshlet  = kMaxMeshletVertices;
    u32                                maxTrianglesPerMeshlet = kMaxMeshletTriangles;
    f32                                coneWeight             = 0.25f;
    u32                                maxLodCount            = kMaxMeshLodLevels;
    std::array<f32, kMaxMeshLodLevels> lodRatios{1.0f, 0.5f, 0.25f, 0.125f};
    f32                                maxSimplificationError = 0.05f;
    u32                                minTrianglesForNextLod = 64U;
    bool                               lockBorders            = true;
    bool                               optimizeVertexCache    = true;
    bool                               optimizeOverdraw       = true;
    bool                               optimizeVertexFetch    = true;
};

struct OptimizedMeshData {
    std::vector<Vertex3D>          vertices{};
    std::vector<u32>               lodIndices{};
    std::vector<MeshLodLevel>      lods{};
    std::vector<MeshletDescriptor> meshlets{};
    std::vector<u32>               meshletVertices{};
    std::vector<u8>                meshletTriangles{};
    AABB                           localBounds{};
    Vec4                           boundingSphere{0.0f, 0.0f, 0.0f, 0.0f};
    std::string                    name{};

    bool IsValid() const noexcept {
        return !vertices.empty() &&
               !lodIndices.empty() &&
               !lods.empty() &&
               !meshlets.empty() &&
               !meshletVertices.empty() &&
               !meshletTriangles.empty() &&
               localBounds.IsValid();
    }

    u32 GetLodCount() const noexcept {
        return static_cast<u32>(lods.size());
    }

    u32 GetTotalMeshletCount() const noexcept {
        return static_cast<u32>(meshlets.size());
    }

    usize EstimateGpuBytes() const noexcept {
        return vertices.size() * sizeof(Vertex3D) +
               lodIndices.size() * sizeof(u32) +
               meshlets.size() * sizeof(MeshletDescriptor) +
               meshletVertices.size() * sizeof(u32) +
               meshletTriangles.size() * sizeof(u8);
    }
};

} // namespace ixion
