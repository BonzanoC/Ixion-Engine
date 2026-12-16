#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/MathTypes.h"
#include "ixion/core/Types.h"

#include <string>
#include <vector>

namespace ixion {

struct Vertex3D {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec2 uv{0.0f, 0.0f};
    Vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f}; // glTF 2.0 TANGENT (w = handedness sign)
};

static_assert(sizeof(Vertex3D) == 48 && alignof(Vertex3D) == 4, "Unexpected Vertex3D ABI layout");

struct MeshData {
    std::vector<Vertex3D> vertices{};
    std::vector<u32>      indices{};
    AABB                  localBounds{};
    std::string           name{};
    std::string           baseColorTexturePath{};

    bool IsValid() const noexcept {
        return !vertices.empty() && !indices.empty();
    }
};

struct ImageData {
    u32             width    = 0;
    u32             height   = 0;
    u32             channels = 4; // Always decoded to RGBA8 (4 channels)
    std::vector<u8> pixels{};

    bool IsValid() const noexcept {
        return width > 0 &&
               height > 0 &&
               channels == 4U &&
               pixels.size() == static_cast<usize>(width) * static_cast<usize>(height) * 4ULL;
    }
};

struct HdrImageData {
    u32              width    = 0;
    u32              height   = 0;
    u32              channels = 4; // Always RGBA32F linear (4 float channels)
    std::vector<f32> pixels{};

    bool IsValid() const noexcept {
        return width > 0 &&
               height > 0 &&
               channels == 4U &&
               pixels.size() == static_cast<usize>(width) * static_cast<usize>(height) * 4ULL;
    }
};

MeshData CreateUnitCubeMesh() noexcept;
MeshData CreateUvSphereMesh(u32 stacks = 24, u32 slices = 32, f32 radius = 0.5f) noexcept;
MeshData CreatePlaneMesh(f32 width = 20.0f, f32 depth = 20.0f, f32 uvScale = 1.0f) noexcept;

} // namespace ixion
