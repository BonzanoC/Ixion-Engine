#pragma once

#include <ixion/core/AABB.h>
#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/engine/Scene.h>
#include <ixion/render/ForwardPlusRenderer.h>

#include <vector>

namespace ixion {

struct IndustrialStressSceneDesc {
    u32  gridX                     = 32U;
    u32  gridZ                     = 32U;
    u32  levelsY                   = 2U;
    u32  occluderWallCount         = 16U;
    u32  dynamicPointLights        = 32U;
    bool includeFloorAndBeacons    = true;
    u32  existingSphereMeshAssetId = 0U; // 0 = register new CreateUvSphereMesh(24, 48, 0.5f)
    u32  existingCubeMeshAssetId   = 0U; // 0 = register new CreateUnitCubeMesh()
};

struct IndustrialStressSceneSummary {
    u32              totalMeshEntities    = 0U;
    u32              denseSphereEntities  = 0U;
    u32              occluderWallEntities = 0U;
    u32              pointLightEntities   = 0U;
    u32              sphereMeshAssetId    = 0U;
    u32              cubeMeshAssetId      = 0U;
    std::vector<u32> registeredMaterialIds{};
    AABB             sceneBounds{};
    Vec3             recommendedCameraPos{};
    Vec3             recommendedCameraTarget{};
};

// Builds a procedural industrial plant stress scene (default 32x32x2 = 2,048 dense multi-LOD spheres
// + 16 solid occluder baffle walls + floor + 4 HDR emissive beacons + CSM sun + primary camera + 32 point lights).
bool BuildIndustrialStressScene(Scene& scene,
                                ForwardPlusRenderer& renderer,
                                const IndustrialStressSceneDesc& desc = {},
                                IndustrialStressSceneSummary* outSummary = nullptr) noexcept;

} // namespace ixion
