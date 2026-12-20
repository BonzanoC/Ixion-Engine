#include <ixion/render/IndustrialStressScene.h>

#include <ixion/core/Log.h>
#include <ixion/core/MathUtils.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshComponent.h>
#include <ixion/engine/MeshData.h>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace ixion {

namespace {

Quat MakeLookRotationFromForward(const Vec3& desiredForward) noexcept {
    const f32 len = glm::length(desiredForward);
    if (len <= kEpsilon) {
        return Quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    const Vec3 fwd   = desiredForward / len;
    const Vec3 upRef = (std::fabs(fwd.y) < 0.99f) ? kWorldUp : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 right = glm::normalize(glm::cross(fwd, upRef));
    const Vec3 up    = glm::cross(right, fwd);
    Mat3 basis(1.0f);
    basis[0] = right;
    basis[1] = up;
    basis[2] = -fwd;
    return glm::normalize(glm::quat_cast(basis));
}

u32 RegisterIndustrialMaterialOrFallback(ForwardPlusRenderer& renderer, const MaterialData& mat) noexcept {
    const u32 id = renderer.RegisterMaterial(mat);
    return id; // 0 is always the pre-registered default material if registry capacity is exhausted
}

} // namespace

bool BuildIndustrialStressScene(Scene& scene,
                                ForwardPlusRenderer& renderer,
                                const IndustrialStressSceneDesc& desc,
                                IndustrialStressSceneSummary* outSummary) noexcept {
    if (outSummary != nullptr) {
        *outSummary = IndustrialStressSceneSummary{};
    }
    if (!renderer.IsInitialized() || desc.gridX == 0U || desc.gridZ == 0U || desc.levelsY == 0U) {
        return false;
    }

    // 1. Reuse canonical sphere/cube mesh IDs if provided by caller (e.g. EditorApp / IxionRuntime),
    //    otherwise register 1 shared dense UV sphere (24x48 -> 4 LODs, 53 meshlets, ~2,208 tris)
    //    and 1 shared unit cube.
    const u32 existingMeshCount = renderer.GetMeshCount();
    u32       sphereId          = 0U;
    u32       cubeId            = 0U;
    AABB      sphereLocalBounds{Vec3{-0.5f, -0.5f, -0.5f}, Vec3{0.5f, 0.5f, 0.5f}};
    AABB      cubeLocalBounds{Vec3{-0.5f, -0.5f, -0.5f}, Vec3{0.5f, 0.5f, 0.5f}};

    if (desc.existingSphereMeshAssetId > 0U && desc.existingSphereMeshAssetId <= existingMeshCount) {
        sphereId = desc.existingSphereMeshAssetId;
    } else {
        const MeshData sphereMesh = CreateUvSphereMesh(24U, 48U, 0.5f);
        sphereId                  = renderer.RegisterMesh(sphereMesh);
        sphereLocalBounds         = sphereMesh.localBounds;
    }

    if (desc.existingCubeMeshAssetId > 0U && desc.existingCubeMeshAssetId <= existingMeshCount) {
        cubeId = desc.existingCubeMeshAssetId;
    } else {
        const MeshData cubeMesh = CreateUnitCubeMesh();
        cubeId                  = renderer.RegisterMesh(cubeMesh);
        cubeLocalBounds         = cubeMesh.localBounds;
    }

    if (sphereId == 0U || cubeId == 0U) {
        IX_LOG_ERROR("IndustrialStressScene", "Failed to register shared sphere/cube meshes.");
        return false;
    }

    // 2. Compact industrial PBR material palette (12 materials total)
    std::vector<u32> registeredMaterialIds{};
    registeredMaterialIds.reserve(12U);
    auto registerTrackedMaterial = [&](const MaterialData& mat) noexcept -> u32 {
        const u32 id = RegisterIndustrialMaterialOrFallback(renderer, mat);
        if (id > 0U) {
            registeredMaterialIds.push_back(id);
        }
        return id;
    };

    struct IndustrialMatSpec {
        const char* name;
        Vec4        baseColor;
        f32         metallic;
        f32         roughness;
    };

    constexpr std::array<IndustrialMatSpec, 8> kSpherePalette{{
        {"IndBrushedSteel",   Vec4{0.76f, 0.78f, 0.80f, 1.0f}, 0.90f, 0.28f},
        {"IndAluminum",       Vec4{0.86f, 0.88f, 0.90f, 1.0f}, 0.95f, 0.20f},
        {"IndCopper",         Vec4{0.92f, 0.56f, 0.36f, 1.0f}, 0.92f, 0.26f},
        {"IndSafetyYellow",   Vec4{0.94f, 0.74f, 0.12f, 1.0f}, 0.12f, 0.42f},
        {"IndSafetyOrange",   Vec4{0.92f, 0.38f, 0.10f, 1.0f}, 0.15f, 0.45f},
        {"IndMachineryBlue",  Vec4{0.16f, 0.42f, 0.74f, 1.0f}, 0.30f, 0.38f},
        {"IndGalvanizedIron", Vec4{0.58f, 0.61f, 0.64f, 1.0f}, 0.78f, 0.48f},
        {"IndDarkTitanium",   Vec4{0.34f, 0.37f, 0.42f, 1.0f}, 0.85f, 0.36f}
    }};

    std::array<u32, 8> sphereMatIds{};
    for (usize i = 0U; i < kSpherePalette.size(); ++i) {
        MaterialData m{};
        m.name            = kSpherePalette[i].name;
        m.baseColorFactor = kSpherePalette[i].baseColor;
        m.metallicFactor  = kSpherePalette[i].metallic;
        m.roughnessFactor = kSpherePalette[i].roughness;
        sphereMatIds[i]   = registerTrackedMaterial(m);
    }

    MaterialData wallMat{};
    wallMat.name            = "IndConcreteOccluder";
    wallMat.baseColorFactor = Vec4{0.26f, 0.28f, 0.31f, 1.0f};
    wallMat.metallicFactor  = 0.05f;
    wallMat.roughnessFactor = 0.88f;
    const u32 wallMatId     = registerTrackedMaterial(wallMat);

    MaterialData floorMat{};
    floorMat.name            = "IndConcreteFloor";
    floorMat.baseColorFactor = Vec4{0.20f, 0.22f, 0.25f, 1.0f};
    floorMat.metallicFactor  = 0.04f;
    floorMat.roughnessFactor = 0.82f;
    const u32 floorMatId     = registerTrackedMaterial(floorMat);

    std::array<u32, 2> beaconMatIds{};
    {
        MaterialData b0{};
        b0.name            = "IndBeaconAmberHDR";
        b0.baseColorFactor = Vec4{0.18f, 0.14f, 0.10f, 1.0f};
        b0.emissiveFactor  = Vec3{6.5f, 3.4f, 0.8f};
        b0.metallicFactor  = 0.1f;
        b0.roughnessFactor = 0.35f;
        beaconMatIds[0]    = registerTrackedMaterial(b0);

        MaterialData b1{};
        b1.name            = "IndBeaconCyanHDR";
        b1.baseColorFactor = Vec4{0.10f, 0.16f, 0.20f, 1.0f};
        b1.emissiveFactor  = Vec3{1.2f, 5.2f, 6.8f};
        b1.metallicFactor  = 0.1f;
        b1.roughnessFactor = 0.35f;
        beaconMatIds[1]    = registerTrackedMaterial(b1);
    }

    // 3. Layout geometry dimensions
    constexpr f32 kStepX = 2.4f;
    constexpr f32 kStepZ = 2.4f;
    constexpr f32 kStepY = 2.5f;
    constexpr f32 kBaseY = 0.85f;

    const f32 halfW      = (desc.gridX > 1U) ? (static_cast<f32>(desc.gridX - 1U) * kStepX * 0.5f) : 1.2f;
    const f32 halfD      = (desc.gridZ > 1U) ? (static_cast<f32>(desc.gridZ - 1U) * kStepZ * 0.5f) : 1.2f;
    const f32 hallW      = std::max(halfW * 2.0f, 4.8f);
    const f32 hallD      = std::max(halfD * 2.0f, 4.8f);
    const f32 topY       = kBaseY + static_cast<f32>(desc.levelsY - 1U) * kStepY + 1.0f;
    const f32 wallHeight = std::max(topY + 1.4f, 4.8f);

    // Camera placed in the front-mid aisle so:
    // - ~30-35% of spheres lie behind the camera (frustumCulledInstanceCount > 0),
    // - Foreground spheres sit close to camera (LOD 0/1),
    // - Distant bays span out to LOD 2/3,
    // - Foreground concrete baffle walls immediately occlude dense blocks behind them (hiZCulledMeshlets > 0).
    const f32  camZ      = halfD * 0.35f + 1.2f;
    const f32  camY      = std::min(kBaseY + static_cast<f32>(desc.levelsY) * 0.9f, wallHeight * 0.55f);
    const Vec3 camPos    = Vec3{0.0f, camY, camZ};
    const Vec3 camTarget = Vec3{0.0f, std::max(camY - 0.5f, 1.0f), -halfD * 0.75f};

    auto& reg = scene.GetRegistry();

    u32 totalMeshEntities    = 0U;
    u32 denseSphereEntities  = 0U;
    u32 occluderWallEntities = 0U;
    u32 pointLightEntities   = 0U;

    // 4. Dense multi-LOD sphere array (default 32 x 32 x 2 = 2,048 instances)
    char nameBuf[64]{};
    for (u32 ly = 0U; ly < desc.levelsY; ++ly) {
        const f32 y = kBaseY + static_cast<f32>(ly) * kStepY;
        for (u32 gz = 0U; gz < desc.gridZ; ++gz) {
            const f32 z = -halfD + static_cast<f32>(gz) * kStepZ;
            for (u32 gx = 0U; gx < desc.gridX; ++gx) {
                const f32 x = -halfW + static_cast<f32>(gx) * kStepX;
                std::snprintf(nameBuf, sizeof(nameBuf), "IndUnit_%u_%u_%u", ly, gz, gx);

                const Entity ent = scene.CreateEntity(nameBuf);
                auto&        tf  = reg.get<TransformComponent>(ent);
                tf.local.position = Vec3{x, y, z};
                scene.MarkTransformDirty(ent);

                const u32 matId = sphereMatIds[(gx + gz * 3U + ly * 5U) % sphereMatIds.size()];
                reg.emplace<MeshComponent>(ent, MeshComponent{sphereId, matId, sphereLocalBounds, true});
                ++denseSphereEntities;
                ++totalMeshEntities;
            }
        }
    }

    // 5. Solid industrial occluder baffle walls (foreground walls guarantee immediate Hi-Z occlusion)
    const f32 wallThickness = 0.70f;
    const f32 nearWallW     = std::clamp(hallW * 0.16f, 3.2f, 12.0f);
    const f32 bayWallW      = std::clamp(hallW * 0.14f, 2.8f, 10.5f);
    const f32 nearDist1     = std::clamp(hallD * 0.10f, 2.2f, 7.2f);
    const f32 nearDist2     = std::clamp(hallD * 0.18f, 3.8f, 13.0f);

    for (u32 w = 0U; w < desc.occluderWallCount; ++w) {
        Vec3 pos{0.0f, wallHeight * 0.5f, 0.0f};
        Vec3 scl{bayWallW, wallHeight, wallThickness};

        if (w == 0U) {
            // Near-left foreground occluder baffle
            pos = Vec3{-nearWallW * 0.62f, wallHeight * 0.5f, camZ - nearDist1};
            scl = Vec3{nearWallW, wallHeight, wallThickness};
        } else if (w == 1U) {
            // Near-right foreground occluder baffle
            pos = Vec3{nearWallW * 0.62f, wallHeight * 0.5f, camZ - nearDist1};
            scl = Vec3{nearWallW, wallHeight, wallThickness};
        } else if (w == 2U) {
            // Central mid-aisle occluder baffle
            pos = Vec3{0.0f, wallHeight * 0.5f, camZ - nearDist2};
            scl = Vec3{nearWallW * 1.15f, wallHeight, wallThickness};
        } else if (w == 3U) {
            // Secondary left/right flank baffle
            pos = Vec3{-std::min(nearWallW * 1.55f, halfW * 0.75f), wallHeight * 0.5f, camZ - nearDist2 * 0.90f};
            scl = Vec3{nearWallW, wallHeight, wallThickness};
        } else {
            // Distributed industrial bay partitions across the plant
            const u32 bayIdx   = w - 4U;
            const u32 bayCols  = 4U;
            const u32 col      = bayIdx % bayCols;
            const u32 row      = bayIdx / bayCols;
            const u32 totalBay = std::max(desc.occluderWallCount - 4U, 1U);
            const u32 bayRows  = std::max((totalBay + bayCols - 1U) / bayCols, 1U);

            const f32 colFrac = (static_cast<f32>(col) + 0.5f) / static_cast<f32>(bayCols) - 0.5f;
            const f32 rowFrac = (static_cast<f32>(row) + 0.5f) / static_cast<f32>(bayRows);
            const f32 zMin    = -halfD * 0.82f;
            const f32 zMax    = camZ - nearDist2 * 1.25f;
            const f32 zPos    = zMax + (zMin - zMax) * rowFrac;
            const f32 xJitter = ((row % 2U) == 0U ? 1.0f : -1.0f) * (bayWallW * 0.18f);

            pos = Vec3{colFrac * hallW * 0.84f + xJitter, wallHeight * 0.5f, zPos};
            scl = Vec3{bayWallW, wallHeight, wallThickness};
        }

        std::snprintf(nameBuf, sizeof(nameBuf), "IndOccluderWall_%u", w);
        const Entity wallEnt = scene.CreateEntity(nameBuf);
        auto&        tf      = reg.get<TransformComponent>(wallEnt);
        tf.local.position    = pos;
        tf.local.scale       = scl;
        scene.MarkTransformDirty(wallEnt);

        reg.emplace<MeshComponent>(wallEnt, MeshComponent{cubeId, wallMatId, cubeLocalBounds, true});
        ++occluderWallEntities;
        ++totalMeshEntities;
    }

    // 6. Optional floor slab and 4 HDR emissive beacons
    if (desc.includeFloorAndBeacons) {
        const Entity floorEnt = scene.CreateEntity("IndPlantFloor");
        auto&        floorTf  = reg.get<TransformComponent>(floorEnt);
        floorTf.local.position = Vec3{0.0f, -0.25f, 0.0f};
        floorTf.local.scale    = Vec3{hallW + 10.0f, 0.5f, hallD + 10.0f};
        scene.MarkTransformDirty(floorEnt);
        reg.emplace<MeshComponent>(floorEnt, MeshComponent{cubeId, floorMatId, cubeLocalBounds, true});
        ++totalMeshEntities;

        const f32 beaconXNear = std::min(4.8f, halfW * 0.65f);
        const f32 beaconXFar  = std::min(12.0f, halfW * 0.70f);
        const f32 beaconZNear = camZ - std::clamp(nearDist1 * 0.65f, 1.5f, 4.5f);
        const f32 beaconZFar  = -halfD * 0.45f;
        const std::array<Vec3, 4> beaconPositions{{
            Vec3{-beaconXNear, 2.2f, beaconZNear},
            Vec3{ beaconXNear, 2.2f, beaconZNear},
            Vec3{-beaconXFar,  2.2f, beaconZFar},
            Vec3{ beaconXFar,  2.2f, beaconZFar}
        }};

        for (u32 b = 0U; b < 4U; ++b) {
            std::snprintf(nameBuf, sizeof(nameBuf), "IndHdrBeacon_%u", b);
            const Entity beaconEnt = scene.CreateEntity(nameBuf);
            auto&        tf        = reg.get<TransformComponent>(beaconEnt);
            tf.local.position      = beaconPositions[b];
            tf.local.scale         = Vec3{0.45f, 4.4f, 0.45f};
            scene.MarkTransformDirty(beaconEnt);
            reg.emplace<MeshComponent>(
                beaconEnt, MeshComponent{cubeId, beaconMatIds[b % beaconMatIds.size()], cubeLocalBounds, true});
            ++totalMeshEntities;
        }
    }

    // 7. Directional Sun light (CSM)
    {
        const Entity sunEnt = scene.CreateEntity("SunDirectionalLight");
        reg.get<TransformComponent>(sunEnt).local.rotation =
            MakeLookRotationFromForward(glm::normalize(Vec3{-0.42f, -0.82f, -0.38f}));
        scene.MarkTransformDirty(sunEnt);

        LightComponent sunLight{};
        sunLight.type        = LightType::Directional;
        sunLight.color       = Vec3{1.0f, 0.96f, 0.90f};
        sunLight.intensity   = 3.2f;
        sunLight.castShadows = true;
        sunLight.enabled     = true;
        reg.emplace<LightComponent>(sunEnt, sunLight);
    }

    // 8. Primary MainCamera entity
    const AABB bounds{
        Vec3{-halfW - 2.0f, -0.5f, -halfD - 2.0f},
        Vec3{ halfW + 2.0f, wallHeight + 1.0f, halfD + 2.0f}
    };
    const f32 hallDiag = std::max(glm::length(bounds.Size()), 20.0f);
    {
        const Entity camEnt = scene.CreateEntity("MainCamera");
        auto&        camTf  = reg.get<TransformComponent>(camEnt);
        camTf.local.position = camPos;
        camTf.local.rotation = MakeLookRotationFromForward(glm::normalize(camTarget - camPos));
        scene.MarkTransformDirty(camEnt);

        CameraComponent camComp{};
        (void)camComp.camera.SetPerspective(
            math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, std::max(hallDiag * 4.0f, 250.0f));
        camComp.isPrimary = true;
        reg.emplace<CameraComponent>(camEnt, camComp);
    }

    // 9. Orbiting industrial point lights
    const std::array<Vec3, 6> lightPalette{{
        Vec3{1.0f, 0.45f, 0.15f},
        Vec3{0.20f, 0.72f, 1.0f},
        Vec3{0.35f, 1.0f, 0.50f},
        Vec3{1.0f, 0.82f, 0.25f},
        Vec3{0.95f, 0.30f, 0.65f},
        Vec3{0.55f, 0.50f, 1.0f}
    }};

    const f32 maxOrbitR  = std::max(std::min(halfW, halfD) * 0.75f, 2.0f);
    const f32 lightRange = std::clamp(hallDiag * 0.18f, 6.0f, 22.0f);

    for (u32 i = 0U; i < desc.dynamicPointLights; ++i) {
        std::snprintf(nameBuf, sizeof(nameBuf), "IndustrialPointLight_%u", i);
        const Entity lightEnt = scene.CreateEntity(nameBuf);

        const f32 ring   = static_cast<f32>(i % 4U);
        const f32 angle  = (2.0f * kPi * static_cast<f32>(i)) /
                           static_cast<f32>(std::max(desc.dynamicPointLights, 1U));
        const f32 orbitR = maxOrbitR * (0.25f + 0.22f * ring);
        const f32 baseH  = kBaseY + 1.2f + 0.9f * static_cast<f32>(i % 3U);

        reg.get<TransformComponent>(lightEnt).local.position = Vec3{
            std::cos(angle) * orbitR,
            baseH,
            std::sin(angle) * orbitR
        };
        scene.MarkTransformDirty(lightEnt);

        LightComponent lc{};
        lc.type      = LightType::Point;
        lc.color     = lightPalette[i % lightPalette.size()];
        lc.intensity = 9.0f;
        lc.range     = lightRange;
        lc.enabled   = true;
        reg.emplace<LightComponent>(lightEnt, lc);
        ++pointLightEntities;
    }

    scene.UpdateWorldTransforms();

    if (outSummary != nullptr) {
        outSummary->totalMeshEntities       = totalMeshEntities;
        outSummary->denseSphereEntities     = denseSphereEntities;
        outSummary->occluderWallEntities    = occluderWallEntities;
        outSummary->pointLightEntities      = pointLightEntities;
        outSummary->sphereMeshAssetId       = sphereId;
        outSummary->cubeMeshAssetId         = cubeId;
        outSummary->registeredMaterialIds   = std::move(registeredMaterialIds);
        outSummary->sceneBounds             = bounds;
        outSummary->recommendedCameraPos    = camPos;
        outSummary->recommendedCameraTarget = camTarget;
    }

    IX_LOG_INFO("IndustrialStressScene",
                "Built industrial stress scene: spheres=%u walls=%u totalMeshes=%u pointLights=%u totalEntities=%zu",
                denseSphereEntities,
                occluderWallEntities,
                totalMeshEntities,
                pointLightEntities,
                scene.GetEntityCount());
    return true;
}

} // namespace ixion
