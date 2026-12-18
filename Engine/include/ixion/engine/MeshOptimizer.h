#pragma once

#include "ixion/engine/MeshData.h"
#include "ixion/engine/MeshletData.h"

#include <string>

namespace ixion {

bool BuildOptimizedMesh(const MeshData& source,
                        OptimizedMeshData& outMesh,
                        const MeshOptimizeOptions& options = {},
                        std::string* outError = nullptr) noexcept;

u32 SelectMeshLodByProjectedError(const OptimizedMeshData& mesh,
                                  f32 distanceToCamera,
                                  f32 worldScale,
                                  f32 fovYRadians,
                                  f32 viewportHeightPixels,
                                  f32 maxPixelError = 1.5f,
                                  u32 previousLod = 0U,
                                  f32 hysteresis = 0.15f) noexcept;

bool ValidateOptimizedMeshIntegrity(const OptimizedMeshData& mesh,
                                    std::string* outError = nullptr) noexcept;

} // namespace ixion
