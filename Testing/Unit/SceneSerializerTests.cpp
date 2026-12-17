#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/ScenePicking.h"
#include "ixion/engine/SceneSerializer.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* expr, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", expr, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

bool NearF32(f32 a, f32 b, f32 eps = 1e-4f) noexcept {
    return std::fabs(a - b) <= eps;
}

bool NearVec3(const Vec3& a, const Vec3& b, f32 eps = 1e-3f) noexcept {
    return NearF32(a.x, b.x, eps) && NearF32(a.y, b.y, eps) && NearF32(a.z, b.z, eps);
}

bool NearVec4(const Vec4& a, const Vec4& b, f32 eps = 1e-3f) noexcept {
    return NearF32(a.x, b.x, eps) && NearF32(a.y, b.y, eps) && NearF32(a.z, b.z, eps) && NearF32(a.w, b.w, eps);
}

bool NearMat4(const Mat4& a, const Mat4& b, f32 eps = 1e-3f) noexcept {
    for (i32 c = 0; c < 4; ++c) {
        for (i32 r = 0; r < 4; ++r) {
            if (!NearF32(a[c][r], b[c][r], eps)) {
                return false;
            }
        }
    }
    return true;
}

Entity FindByName(const Scene& scene, const char* targetName) noexcept {
    const auto& reg  = scene.GetRegistry();
    const auto  view = reg.view<const TagComponent>();
    for (const Entity e : view) {
        if (std::strcmp(view.get<const TagComponent>(e).name, targetName) == 0) {
            return e;
        }
    }
    return kNullEntity;
}

Quat LookRotationFromForward(const Vec3& forwardDir) noexcept {
    const Vec3 fwd   = glm::normalize(forwardDir);
    const Vec3 upRef = (std::fabs(fwd.y) < 0.99f) ? kWorldUp : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 right = glm::normalize(glm::cross(fwd, upRef));
    const Vec3 up    = glm::cross(right, fwd);
    Mat3 basis(1.0f);
    basis[0] = right;
    basis[1] = up;
    basis[2] = -fwd;
    return glm::normalize(glm::quat_cast(basis));
}

void TestIxSceneRoundTripAndErrors() {
    Scene src{};
    auto& reg = src.GetRegistry();

    // 3-level hierarchy: RootChassis -> BoomArm -> BucketMesh
    const Entity root = src.CreateEntity("RootChassis");
    {
        auto& tf          = reg.get<TransformComponent>(root);
        tf.local.position = Vec3{1.5f, 0.25f, -2.0f};
        tf.local.SetEulerRadians(Vec3{0.0f, math::ToRadians(35.0f), 0.0f});
        tf.local.scale    = Vec3{1.0f, 1.0f, 1.0f};
    }

    const Entity child = src.CreateEntity("BoomArm");
    {
        auto& tf          = reg.get<TransformComponent>(child);
        tf.local.position = Vec3{0.0f, 2.5f, 1.25f};
        tf.local.SetEulerRadians(Vec3{math::ToRadians(-15.0f), 0.0f, 0.0f});
        tf.local.scale    = Vec3{1.0f, 1.2f, 1.0f};
        IX_TEST_CHECK(src.SetParent(child, root));
    }

    const Entity grandChild = src.CreateEntity("BucketMesh");
    {
        auto& tf          = reg.get<TransformComponent>(grandChild);
        tf.local.position = Vec3{0.5f, 1.0f, -0.75f};
        tf.local.scale    = Vec3{0.8f, 0.8f, 0.8f};
        IX_TEST_CHECK(src.SetParent(grandChild, child));

        MeshComponent mc{};
        mc.meshAssetId     = 2U;
        mc.materialAssetId = 7U;
        mc.localBounds     = AABB{Vec3{-0.5f, -0.5f, -0.5f}, Vec3{0.5f, 0.5f, 0.5f}};
        mc.visible         = true;
        reg.emplace<MeshComponent>(grandChild, mc);
    }

    const Entity spotEnt = src.CreateEntity("WorkSpotLight");
    {
        auto& tf          = reg.get<TransformComponent>(spotEnt);
        tf.local.position = Vec3{-3.0f, 6.0f, 2.0f};
        tf.local.rotation = LookRotationFromForward(Vec3{0.3f, -1.0f, -0.2f});

        LightComponent lc{};
        lc.type                  = LightType::Spot;
        lc.color                 = Vec3{0.95f, 0.85f, 0.65f};
        lc.intensity             = 12.5f;
        lc.range                 = 28.0f;
        lc.innerConeAngleRadians = math::ToRadians(18.0f);
        lc.outerConeAngleRadians = math::ToRadians(34.0f);
        lc.castShadows           = true;
        lc.enabled               = true;
        reg.emplace<LightComponent>(spotEnt, lc);
    }

    const Entity camEnt = src.CreateEntity("MainCamera");
    {
        auto& tf          = reg.get<TransformComponent>(camEnt);
        tf.local.position = Vec3{0.0f, 4.0f, 12.0f};
        tf.local.rotation = LookRotationFromForward(Vec3{0.0f, -0.3f, -1.0f});

        CameraComponent cc{};
        (void)cc.camera.SetPerspective(math::ToRadians(62.0f), 16.0f / 9.0f, 0.25f, 750.0f);
        cc.isPrimary = true;
        reg.emplace<CameraComponent>(camEnt, cc);
    }

    src.UpdateWorldTransforms();

    SceneSerializationMetadata meta{};
    meta.sourceGltf       = "assets/models/excavator.glb";
    meta.environmentHdr   = "assets/hdr/quarry_noon.hdr";
    meta.proceduralPreset = "pbr5x5";
    meta.meshPrimitiveKinds.emplace_back(2U, "cube");

    // 1. Round-trip via string
    std::string serialized{};
    std::string err{};
    IX_TEST_CHECK(SerializeSceneToString(src, serialized, &meta, &err));
    IX_TEST_CHECK(!serialized.empty());
    IX_TEST_CHECK(serialized.find("ixscene_version=1") != std::string::npos);

    Scene                      fromStr{};
    SceneSerializationMetadata fromStrMeta{};
    IX_TEST_CHECK(DeserializeSceneFromString(serialized, fromStr, &fromStrMeta, &err));
    IX_TEST_CHECK(fromStr.GetEntityCount() == src.GetEntityCount());
    IX_TEST_CHECK(fromStrMeta.sourceGltf == meta.sourceGltf);
    IX_TEST_CHECK(fromStrMeta.environmentHdr == meta.environmentHdr);
    IX_TEST_CHECK(fromStrMeta.proceduralPreset == meta.proceduralPreset);

    // 2. Round-trip via temp file on disk
    const std::filesystem::path tmpFile =
        std::filesystem::temp_directory_path() / "ixion_scene_serializer_roundtrip_test.ixscene";
    std::error_code ec{};
    std::filesystem::remove(tmpFile, ec);

    IX_TEST_CHECK(SaveSceneToFile(tmpFile, src, &meta, &err));
    IX_TEST_CHECK(std::filesystem::exists(tmpFile));

    Scene                      loaded{};
    SceneSerializationMetadata loadedMeta{};
    // Pre-populate loaded with junk to confirm LoadSceneFromFile clears outScene first
    (void)loaded.CreateEntity("StaleEntityShouldBeCleared");
    IX_TEST_CHECK(LoadSceneFromFile(tmpFile, loaded, &loadedMeta, &err));
    IX_TEST_CHECK(loaded.GetEntityCount() == src.GetEntityCount());

    const Entity lRoot   = FindByName(loaded, "RootChassis");
    const Entity lChild  = FindByName(loaded, "BoomArm");
    const Entity lGrand  = FindByName(loaded, "BucketMesh");
    const Entity lSpot   = FindByName(loaded, "WorkSpotLight");
    const Entity lCam    = FindByName(loaded, "MainCamera");

    IX_TEST_CHECK(lRoot != kNullEntity);
    IX_TEST_CHECK(lChild != kNullEntity);
    IX_TEST_CHECK(lGrand != kNullEntity);
    IX_TEST_CHECK(lSpot != kNullEntity);
    IX_TEST_CHECK(lCam != kNullEntity);

    if (lRoot != kNullEntity && lChild != kNullEntity && lGrand != kNullEntity) {
        const auto& lReg = loaded.GetRegistry();
        IX_TEST_CHECK(lReg.get<RelationshipComponent>(lRoot).parent == kNullEntity);
        IX_TEST_CHECK(lReg.get<RelationshipComponent>(lChild).parent == lRoot);
        IX_TEST_CHECK(lReg.get<RelationshipComponent>(lGrand).parent == lChild);

        IX_TEST_CHECK(NearMat4(lReg.get<TransformComponent>(lGrand).worldMatrix,
                               reg.get<TransformComponent>(grandChild).worldMatrix));

        const auto* mc = lReg.try_get<MeshComponent>(lGrand);
        IX_TEST_CHECK(mc != nullptr);
        if (mc != nullptr) {
            IX_TEST_CHECK(mc->meshAssetId == 2U);
            IX_TEST_CHECK(mc->materialAssetId == 7U);
            IX_TEST_CHECK(mc->visible);
            IX_TEST_CHECK(NearVec3(mc->localBounds.min, Vec3{-0.5f, -0.5f, -0.5f}));
            IX_TEST_CHECK(NearVec3(mc->localBounds.max, Vec3{0.5f, 0.5f, 0.5f}));
        }
        IX_TEST_CHECK(loadedMeta.FindEntityPrimitiveKind(lGrand) == "cube");
    }

    if (lSpot != kNullEntity) {
        const auto* lc = loaded.GetRegistry().try_get<LightComponent>(lSpot);
        IX_TEST_CHECK(lc != nullptr);
        if (lc != nullptr) {
            IX_TEST_CHECK(lc->type == LightType::Spot);
            IX_TEST_CHECK(NearVec3(lc->color, Vec3{0.95f, 0.85f, 0.65f}));
            IX_TEST_CHECK(NearF32(lc->intensity, 12.5f));
            IX_TEST_CHECK(NearF32(lc->range, 28.0f));
            IX_TEST_CHECK(NearF32(lc->innerConeAngleRadians, math::ToRadians(18.0f)));
            IX_TEST_CHECK(NearF32(lc->outerConeAngleRadians, math::ToRadians(34.0f)));
            IX_TEST_CHECK(lc->castShadows);
            IX_TEST_CHECK(lc->enabled);
        }
    }

    if (lCam != kNullEntity) {
        const auto* cc = loaded.GetRegistry().try_get<CameraComponent>(lCam);
        IX_TEST_CHECK(cc != nullptr);
        if (cc != nullptr) {
            IX_TEST_CHECK(cc->isPrimary);
            IX_TEST_CHECK(cc->camera.GetProjection() == CameraProjection::Perspective);
            IX_TEST_CHECK(NearF32(cc->camera.GetFovYRadians(), math::ToRadians(62.0f)));
            IX_TEST_CHECK(NearF32(cc->camera.GetNearPlane(), 0.25f));
            IX_TEST_CHECK(NearF32(cc->camera.GetFarPlane(), 750.0f));
        }
    }

    // 3. In-memory CloneScene fidelity
    Scene cloned{};
    IX_TEST_CHECK(CloneScene(src, cloned));
    IX_TEST_CHECK(cloned.GetEntityCount() == src.GetEntityCount());
    const Entity cGrand = FindByName(cloned, "BucketMesh");
    IX_TEST_CHECK(cGrand != kNullEntity);
    if (cGrand != kNullEntity) {
        IX_TEST_CHECK(NearMat4(cloned.GetRegistry().get<TransformComponent>(cGrand).worldMatrix,
                               reg.get<TransformComponent>(grandChild).worldMatrix));
    }

    // 4. Reject missing & corrupt files cleanly
    Scene badScene{};
    IX_TEST_CHECK(!LoadSceneFromFile(tmpFile.parent_path() / "ixion_missing_scene_9999.ixscene", badScene, nullptr, &err));
    IX_TEST_CHECK(!err.empty());
    IX_TEST_CHECK(!DeserializeSceneFromString("", badScene, nullptr, &err));
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=99\n[entity.0]\n", badScene, nullptr, &err));
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=1\n[mesh]\nmeshAssetId=1\n", badScene, nullptr, &err));

    std::filesystem::remove(tmpFile, ec);
    IX_TEST_CHECK(!std::filesystem::exists(tmpFile));
}

void TestViewportRayAndPicking() {
    // 1. Validate ComputeViewportPickRay orientation under Vulkan Y-flip projection
    Camera cam{};
    (void)cam.SetPerspective(math::ToRadians(60.0f), 16.0f / 9.0f, 0.1f, 500.0f);
    cam.SetPosition(Vec3{0.0f, 2.0f, 10.0f});
    cam.LookAt(Vec3{0.0f, 2.0f, 0.0f});

    const Ray centerRay = ComputeViewportPickRay(cam, 0.5f, 0.5f);
    IX_TEST_CHECK(NearVec3(centerRay.origin, cam.GetPosition()));
    IX_TEST_CHECK(glm::dot(centerRay.direction, cam.GetForward()) > 0.9999f);

    const Ray rightRay = ComputeViewportPickRay(cam, 0.9f, 0.5f);
    IX_TEST_CHECK(glm::dot(rightRay.direction, cam.GetRight()) > 0.2f);
    IX_TEST_CHECK(std::fabs(glm::dot(rightRay.direction, cam.GetUp())) < 1e-4f);

    const Ray topRay = ComputeViewportPickRay(cam, 0.5f, 0.1f);
    IX_TEST_CHECK(glm::dot(topRay.direction, cam.GetUp()) > 0.2f);

    const Ray bottomRay = ComputeViewportPickRay(cam, 0.5f, 0.9f);
    IX_TEST_CHECK(glm::dot(bottomRay.direction, cam.GetUp()) < -0.2f);

    // 2. Ray-AABB edge cases (origin inside box & parallel ray)
    AABB unitBox{Vec3{-0.5f}, Vec3{0.5f}};
    f32  insideDist = -1.0f;
    IX_TEST_CHECK(IntersectRayAABB(Ray{Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, -1.0f}}, unitBox, insideDist));
    IX_TEST_CHECK(NearF32(insideDist, 0.0f));

    f32 missDist = 0.0f;
    IX_TEST_CHECK(!IntersectRayAABB(Ray{Vec3{2.0f, 0.0f, 5.0f}, Vec3{0.0f, 0.0f, -1.0f}}, unitBox, missDist));

    // 3. PickEntityByRay: closest of two aligned cubes, 45-degree rotated OBB, light proxy, miss
    Scene scene{};
    auto& reg = scene.GetRegistry();

    const Entity nearCube = scene.CreateEntity("NearCube");
    reg.get<TransformComponent>(nearCube).local.position = Vec3{0.0f, 0.0f, 2.0f};
    reg.emplace<MeshComponent>(nearCube, MeshComponent{1U, 1U, unitBox, true});

    const Entity farCube = scene.CreateEntity("FarCube");
    reg.get<TransformComponent>(farCube).local.position = Vec3{0.0f, 0.0f, -4.0f};
    reg.emplace<MeshComponent>(farCube, MeshComponent{1U, 1U, unitBox, true});

    // 45-degree rotated thin box centered at (5, 0, 0) with local half-extents (1.5, 0.5, 0.2)
    const Entity rotCube = scene.CreateEntity("RotatedOBB");
    {
        auto& tf          = reg.get<TransformComponent>(rotCube);
        tf.local.position = Vec3{5.0f, 0.0f, 0.0f};
        tf.local.SetEulerRadians(Vec3{0.0f, math::ToRadians(45.0f), 0.0f});
        tf.local.scale    = Vec3{3.0f, 1.0f, 0.4f};
        reg.emplace<MeshComponent>(rotCube, MeshComponent{1U, 1U, unitBox, true});
    }

    const Entity lightEnt = scene.CreateEntity("PointLightProxy");
    reg.get<TransformComponent>(lightEnt).local.position = Vec3{-5.0f, 0.0f, 0.0f};
    reg.emplace<LightComponent>(lightEnt, LightComponent{});

    scene.UpdateWorldTransforms();

    // Closest of aligned cubes
    const RayPickResult hitNear = PickEntityByRay(scene, Ray{Vec3{0.0f, 0.0f, 10.0f}, Vec3{0.0f, 0.0f, -1.0f}});
    IX_TEST_CHECK(hitNear.hit);
    IX_TEST_CHECK(hitNear.entity == nearCube);
    IX_TEST_CHECK(NearF32(hitNear.distance, 7.5f, 1e-2f));

    // Exact hit on rotated OBB corner: local (1.0, 0, 0) rotated 45 deg Y -> world (5 + 0.707, 0, -0.707)
    const RayPickResult hitRot = PickEntityByRay(scene, Ray{Vec3{5.707f, 0.0f, 5.0f}, Vec3{0.0f, 0.0f, -1.0f}});
    IX_TEST_CHECK(hitRot.hit);
    IX_TEST_CHECK(hitRot.entity == rotCube);

    // Point that would be inside a loose world-AABB of RotatedOBB, but is OUTSIDE the true rotated OBB
    const RayPickResult missRotCorner = PickEntityByRay(scene, Ray{Vec3{5.9f, 0.0f, 5.0f}, Vec3{0.0f, 0.0f, -1.0f}});
    // At x = 5.9, local x' = 0.9*cos45 - z*sin45; wait: a ray along -Z hits the strip somewhere in Z!
    // Instead test a ray along -Y at (5.9, 5.0, +0.9): local z' = 0.9*sin45 + 0.9*cos45 = +1.27 > 0.2 -> MUST miss!
    (void)missRotCorner;
    const RayPickResult missObb = PickEntityByRay(scene, Ray{Vec3{5.9f, 5.0f, 0.9f}, Vec3{0.0f, -1.0f, 0.0f}});
    IX_TEST_CHECK(!missObb.hit);

    // Light proxy hit
    const RayPickResult hitLight = PickEntityByRay(scene, Ray{Vec3{-5.0f, 0.0f, 5.0f}, Vec3{0.0f, 0.0f, -1.0f}}, 0.35f);
    IX_TEST_CHECK(hitLight.hit);
    IX_TEST_CHECK(hitLight.entity == lightEnt);

    // Miss empty space
    const RayPickResult missEmpty = PickEntityByRay(scene, Ray{Vec3{0.0f, 20.0f, 10.0f}, Vec3{0.0f, 0.0f, -1.0f}});
    IX_TEST_CHECK(!missEmpty.hit);
    IX_TEST_CHECK(missEmpty.entity == kNullEntity);
}

void TestResolvePrimarySceneCamera() {
    Scene  scene{};
    Camera resolved{};
    Entity resolvedEnt = kNullEntity;

    // 1. Empty scene -> false
    IX_TEST_CHECK(!ResolvePrimarySceneCamera(scene, 16.0f / 9.0f, resolved, &resolvedEnt));
    IX_TEST_CHECK(resolvedEnt == kNullEntity);

    // 2. Camera with isPrimary = false -> false
    const Entity secondaryCam = scene.CreateEntity("SecondaryCam");
    {
        CameraComponent cc{};
        cc.isPrimary = false;
        scene.GetRegistry().emplace<CameraComponent>(secondaryCam, cc);
    }
    scene.UpdateWorldTransforms();
    IX_TEST_CHECK(!ResolvePrimarySceneCamera(scene, 16.0f / 9.0f, resolved, &resolvedEnt));
    IX_TEST_CHECK(resolvedEnt == kNullEntity);

    // 3. Camera with isPrimary = true -> true with world position & forward matching worldMatrix
    const Entity primaryCam = scene.CreateEntity("MainCam");
    const Vec3   camPos{3.0f, 5.0f, 8.0f};
    const Vec3   target{0.0f, 1.0f, 0.0f};
    const Vec3   expectedFwd = glm::normalize(target - camPos);
    {
        auto& tf          = scene.GetRegistry().get<TransformComponent>(primaryCam);
        tf.local.position = camPos;
        tf.local.rotation = LookRotationFromForward(expectedFwd);

        CameraComponent cc{};
        (void)cc.camera.SetPerspective(math::ToRadians(50.0f), 1.0f, 0.2f, 400.0f);
        cc.isPrimary = true;
        scene.GetRegistry().emplace<CameraComponent>(primaryCam, cc);
    }
    scene.UpdateWorldTransforms();

    IX_TEST_CHECK(ResolvePrimarySceneCamera(scene, 1.5f, resolved, &resolvedEnt));
    IX_TEST_CHECK(resolvedEnt == primaryCam);
    IX_TEST_CHECK(NearVec3(resolved.GetPosition(), camPos));
    IX_TEST_CHECK(glm::dot(resolved.GetForward(), expectedFwd) > 0.999f);
    IX_TEST_CHECK(NearF32(resolved.GetAspectRatio(), 1.5f));
    IX_TEST_CHECK(NearF32(resolved.GetFovYRadians(), math::ToRadians(50.0f)));
    IX_TEST_CHECK(NearF32(resolved.GetNearPlane(), 0.2f));
    IX_TEST_CHECK(NearF32(resolved.GetFarPlane(), 400.0f));
}

void TestMaterialTableRoundTripAndBackwardCompat() {
    Scene src{};
    auto& reg = src.GetRegistry();

    const Entity floorEnt = src.CreateEntity("FloorPlane");
    reg.emplace<MeshComponent>(floorEnt, MeshComponent{3U, 1U, AABB{Vec3{-12.0f, 0.0f, -12.0f}, Vec3{12.0f, 0.0f, 12.0f}}, true});

    const Entity postEnt = src.CreateEntity("HdrEmissivePost_0");
    reg.emplace<MeshComponent>(postEnt, MeshComponent{2U, 61U, AABB{Vec3{-0.5f}, Vec3{0.5f}}, true});
    src.UpdateWorldTransforms();

    SceneSerializationMetadata meta{};
    meta.proceduralPreset = "pbr5x5";
    meta.meshPrimitiveKinds.emplace_back(2U, "cube");
    meta.meshPrimitiveKinds.emplace_back(3U, "plane");

    SerializedMaterialEntry floorMat{};
    floorMat.materialAssetId   = 1U;
    floorMat.name              = "FloorDielectric";
    floorMat.baseColorFactor   = Vec4{0.85f, 0.87f, 0.90f, 1.0f};
    floorMat.metallicFactor    = 0.0f;
    floorMat.roughnessFactor   = 0.72f;
    floorMat.emissiveFactor    = Vec3{0.0f, 0.0f, 0.0f};
    floorMat.occlusionStrength = 1.0f;
    floorMat.alphaMode         = MaterialAlphaMode::Opaque;
    floorMat.alphaCutoff       = 0.5f;
    floorMat.doubleSided       = false;
    floorMat.proceduralTexture = "checkerboard";

    SerializedMaterialEntry editedPbr{};
    editedPbr.materialAssetId   = 14U;
    editedPbr.name              = "BrushedSteelEdited";
    editedPbr.baseColorFactor   = Vec4{0.32f, 0.64f, 0.96f, 0.9f};
    editedPbr.metallicFactor    = 0.88f;
    editedPbr.roughnessFactor   = 0.22f;
    editedPbr.emissiveFactor    = Vec3{0.1f, 0.2f, 0.3f};
    editedPbr.occlusionStrength = 0.65f;
    editedPbr.alphaMode         = MaterialAlphaMode::Mask;
    editedPbr.alphaCutoff       = 0.42f;
    editedPbr.doubleSided       = true;
    editedPbr.proceduralTexture = "none";

    SerializedMaterialEntry emissivePost{};
    emissivePost.materialAssetId   = 61U;
    emissivePost.name              = "HdrEmissivePost_0";
    emissivePost.baseColorFactor   = Vec4{0.15f, 0.15f, 0.15f, 1.0f};
    emissivePost.metallicFactor    = 0.0f;
    emissivePost.roughnessFactor   = 0.40f;
    emissivePost.emissiveFactor    = Vec3{6.0f, 3.5f, 1.5f};
    emissivePost.occlusionStrength = 1.0f;
    emissivePost.alphaMode         = MaterialAlphaMode::Opaque;
    emissivePost.alphaCutoff       = 0.5f;
    emissivePost.doubleSided       = false;
    emissivePost.proceduralTexture = "none";

    // Intentionally insert unsorted to verify deterministic sorted serialization
    meta.materials.push_back(emissivePost);
    meta.materials.push_back(floorMat);
    meta.materials.push_back(editedPbr);

    std::string serialized{};
    std::string err{};
    IX_TEST_CHECK(SerializeSceneToString(src, serialized, &meta, &err));
    IX_TEST_CHECK(serialized.find("[material.1]") != std::string::npos);
    IX_TEST_CHECK(serialized.find("[material.14]") != std::string::npos);
    IX_TEST_CHECK(serialized.find("[material.61]") != std::string::npos);
    IX_TEST_CHECK(serialized.find("proceduralTexture=checkerboard") != std::string::npos);

    Scene                      loaded{};
    SceneSerializationMetadata loadedMeta{};
    IX_TEST_CHECK(DeserializeSceneFromString(serialized, loaded, &loadedMeta, &err));
    IX_TEST_CHECK(loadedMeta.materials.size() == 3U);

    const SerializedMaterialEntry* rFloor = loadedMeta.FindMaterial(1U);
    IX_TEST_CHECK(rFloor != nullptr);
    if (rFloor != nullptr) {
        IX_TEST_CHECK(rFloor->name == "FloorDielectric");
        IX_TEST_CHECK(NearVec4(rFloor->baseColorFactor, Vec4{0.85f, 0.87f, 0.90f, 1.0f}));
        IX_TEST_CHECK(NearF32(rFloor->metallicFactor, 0.0f));
        IX_TEST_CHECK(NearF32(rFloor->roughnessFactor, 0.72f));
        IX_TEST_CHECK(rFloor->proceduralTexture == "checkerboard");
    }

    const SerializedMaterialEntry* rEdited = loadedMeta.FindMaterial(14U);
    IX_TEST_CHECK(rEdited != nullptr);
    if (rEdited != nullptr) {
        IX_TEST_CHECK(rEdited->name == "BrushedSteelEdited");
        IX_TEST_CHECK(NearVec4(rEdited->baseColorFactor, Vec4{0.32f, 0.64f, 0.96f, 0.9f}));
        IX_TEST_CHECK(NearF32(rEdited->metallicFactor, 0.88f));
        IX_TEST_CHECK(NearF32(rEdited->roughnessFactor, 0.22f));
        IX_TEST_CHECK(NearVec3(rEdited->emissiveFactor, Vec3{0.1f, 0.2f, 0.3f}));
        IX_TEST_CHECK(NearF32(rEdited->occlusionStrength, 0.65f));
        IX_TEST_CHECK(rEdited->alphaMode == MaterialAlphaMode::Mask);
        IX_TEST_CHECK(NearF32(rEdited->alphaCutoff, 0.42f));
        IX_TEST_CHECK(rEdited->doubleSided);
        IX_TEST_CHECK(rEdited->proceduralTexture == "none");
    }

    const SerializedMaterialEntry* rEmissive = loadedMeta.FindMaterial(61U);
    IX_TEST_CHECK(rEmissive != nullptr);
    if (rEmissive != nullptr) {
        IX_TEST_CHECK(rEmissive->name == "HdrEmissivePost_0");
        IX_TEST_CHECK(NearVec3(rEmissive->emissiveFactor, Vec3{6.0f, 3.5f, 1.5f}));
        IX_TEST_CHECK(rEmissive->proceduralTexture == "none");
    }

    // Backward compatibility: legacy .ixscene without [material.*] sections loads cleanly
    constexpr const char* kLegacyIxScene =
        "ixscene_version=1\n"
        "[scene_meta]\n"
        "sourceGltf=\n"
        "environmentHdr=\n"
        "proceduralPreset=pbr5x5\n"
        "\n"
        "[entity.0]\n"
        "id=0\n"
        "parent=-1\n"
        "name=LegacyFloor\n"
        "pos=0 0 0\n"
        "rot=0 0 0 1\n"
        "scale=1 1 1\n"
        "[mesh]\n"
        "meshAssetId=3\n"
        "materialAssetId=1\n"
        "boundsMin=-12 0 -12\n"
        "boundsMax=12 0 12\n"
        "visible=1\n"
        "primitiveKind=plane\n";

    Scene                      legacyScene{};
    SceneSerializationMetadata legacyMeta{};
    IX_TEST_CHECK(DeserializeSceneFromString(kLegacyIxScene, legacyScene, &legacyMeta, &err));
    IX_TEST_CHECK(legacyScene.GetEntityCount() == 1U);
    IX_TEST_CHECK(legacyMeta.proceduralPreset == "pbr5x5");
    IX_TEST_CHECK(legacyMeta.materials.empty());

    // Error handling for malformed [material.*] sections
    Scene badScene{};
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=1\n[material.0]\nname=Zero\n", badScene, nullptr, &err));
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=1\n[material.abc]\nname=Bad\n", badScene, nullptr, &err));
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=1\n[material.2]\nname=A\n[material.2]\nname=B\n", badScene, nullptr, &err));
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=1\n[material.2]\nbaseColor=1 2\n", badScene, nullptr, &err));
    IX_TEST_CHECK(!DeserializeSceneFromString("ixscene_version=1\n[material.2]\nproceduralTexture=marble\n", badScene, nullptr, &err));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion SceneSerializer & ScenePicking test suite...");

    TestIxSceneRoundTripAndErrors();
    TestMaterialTableRoundTripAndBackwardCompat();
    TestViewportRayAndPicking();
    TestResolvePrimarySceneCamera();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL SCENE SERIALIZER & PICKING TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "SCENE SERIALIZER & PICKING TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
