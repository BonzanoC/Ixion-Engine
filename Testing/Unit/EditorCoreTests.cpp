#include "ixion/core/Log.h"
#include "ixion/editor/ModuleAuditor.h"
#include "ixion/editor/PlaySessionController.h"
#include "ixion/editor/ProjectManifest.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/Scene.h"
#include "ixion/render/ForwardPlusRenderer.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>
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

void TestProjectManifestTemplatesAndRoundTrip() {
    // 1. Default modules for all 4 templates
    const ProjectModuleFlags min2d = GetDefaultModulesForTemplate(ProjectTemplate::Minimal2D);
    IX_TEST_CHECK(HasFlag(min2d, ProjectModuleFlags::Core));
    IX_TEST_CHECK(!HasFlag(min2d, ProjectModuleFlags::Render3D));
    IX_TEST_CHECK(!HasFlag(min2d, ProjectModuleFlags::Telemetry));

    const ProjectModuleFlags ind3d = GetDefaultModulesForTemplate(ProjectTemplate::Industrial3D);
    IX_TEST_CHECK(HasFlag(ind3d, ProjectModuleFlags::Core));
    IX_TEST_CHECK(HasFlag(ind3d, ProjectModuleFlags::Render3D));
    IX_TEST_CHECK(HasFlag(ind3d, ProjectModuleFlags::CsmShadows));
    IX_TEST_CHECK(HasFlag(ind3d, ProjectModuleFlags::BloomHdr));
    IX_TEST_CHECK(HasFlag(ind3d, ProjectModuleFlags::IblEnvironment));
    IX_TEST_CHECK(HasFlag(ind3d, ProjectModuleFlags::EditorImGuizmo));
    IX_TEST_CHECK(!HasFlag(ind3d, ProjectModuleFlags::Telemetry));

    const ProjectModuleFlags twin = GetDefaultModulesForTemplate(ProjectTemplate::TelemetryTwin);
    IX_TEST_CHECK(HasFlag(twin, ProjectModuleFlags::Core));
    IX_TEST_CHECK(HasFlag(twin, ProjectModuleFlags::Render3D));
    IX_TEST_CHECK(HasFlag(twin, ProjectModuleFlags::Telemetry));
    IX_TEST_CHECK(HasFlag(twin, ProjectModuleFlags::EditorImPlot));
    IX_TEST_CHECK(HasFlag(twin, ProjectModuleFlags::EditorImGuizmo));

    const ProjectModuleFlags headless = GetDefaultModulesForTemplate(ProjectTemplate::HeadlessSimulation);
    IX_TEST_CHECK(HasFlag(headless, ProjectModuleFlags::Core));
    IX_TEST_CHECK(HasFlag(headless, ProjectModuleFlags::Telemetry));
    IX_TEST_CHECK(!HasFlag(headless, ProjectModuleFlags::Render3D));

    // 2. CreateProjectOnDisk + LoadProjectManifest round-trip in temp directory
    const std::filesystem::path tmpRoot =
        std::filesystem::temp_directory_path() / "ixion_editor_core_manifest_test";
    std::error_code ec{};
    std::filesystem::remove_all(tmpRoot, ec);

    ProjectManifest src = MakeDefaultProjectManifest("Excavator Twin 01", tmpRoot, ProjectTemplate::TelemetryTwin);
    src.targetTier      = TierLevel::Tier1;
    src.sceneFiles.push_back("scenes/quarry.ixscene");

    std::filesystem::path createdPath{};
    std::string           err{};
    IX_TEST_CHECK(CreateProjectOnDisk(src, &createdPath, &err));
    IX_TEST_CHECK(!createdPath.empty());
    IX_TEST_CHECK(std::filesystem::exists(createdPath));
    IX_TEST_CHECK(std::filesystem::is_directory(tmpRoot / "assets"));
    IX_TEST_CHECK(std::filesystem::is_directory(tmpRoot / "scenes"));
    IX_TEST_CHECK(std::filesystem::is_directory(tmpRoot / "exports"));

    ProjectManifest loaded{};
    IX_TEST_CHECK(LoadProjectManifest(createdPath, loaded, &err));
    IX_TEST_CHECK(loaded.formatVersion == src.formatVersion);
    IX_TEST_CHECK(loaded.name == src.name);
    IX_TEST_CHECK(loaded.templateType == ProjectTemplate::TelemetryTwin);
    IX_TEST_CHECK(loaded.targetTier == TierLevel::Tier1);
    IX_TEST_CHECK(loaded.enabledModules == src.enabledModules);
    IX_TEST_CHECK(loaded.defaultScene == src.defaultScene);
    IX_TEST_CHECK(loaded.sceneFiles.size() == 2U);
    IX_TEST_CHECK(loaded.sceneFiles[1] == "scenes/quarry.ixscene");

    // 3. Forced preservation of ProjectModuleFlags::Core even if edited to Core=false on disk
    const std::filesystem::path coreFalsePath = tmpRoot / "core_false.ixproj";
    {
        std::ofstream f(coreFalsePath, std::ios::binary | std::ios::trunc);
        f << "[project]\nformat_version=1\nname=CoreTest\ntemplate=Minimal2D\ntarget_tier=Tier0\n"
          << "[modules]\nCore=false\nRender3D=false\n";
    }
    ProjectManifest coreLoaded{};
    IX_TEST_CHECK(LoadProjectManifest(coreFalsePath, coreLoaded, &err));
    IX_TEST_CHECK(HasFlag(coreLoaded.enabledModules, ProjectModuleFlags::Core));
    IX_TEST_CHECK(!HasFlag(coreLoaded.enabledModules, ProjectModuleFlags::Render3D));

    // 4. Reject non-existent, empty, and corrupt files
    ProjectManifest bad{};
    IX_TEST_CHECK(!LoadProjectManifest(tmpRoot / "does_not_exist.ixproj", bad, &err));
    IX_TEST_CHECK(!err.empty());

    const std::filesystem::path emptyPath = tmpRoot / "empty.ixproj";
    {
        std::ofstream f(emptyPath, std::ios::binary | std::ios::trunc);
    }
    IX_TEST_CHECK(!LoadProjectManifest(emptyPath, bad, &err));

    const std::filesystem::path corruptPath = tmpRoot / "corrupt.ixproj";
    {
        std::ofstream f(corruptPath, std::ios::binary | std::ios::trunc);
        f << "[project]\nnot_a_key_value_line\n";
    }
    IX_TEST_CHECK(!LoadProjectManifest(corruptPath, bad, &err));

    std::filesystem::remove_all(tmpRoot, ec);
    IX_TEST_CHECK(!std::filesystem::exists(tmpRoot));
}

void TestModuleAuditorOnSceneAndRenderer() {
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend = RhiBackend::Null;
    auto device = CreateRhiDevice(devDesc);
    IX_TEST_CHECK(device != nullptr);
    if (!device) {
        return;
    }

    const std::array<u32, 4> dummySpirv{kSpirvMagicNumber, 0x00010600U, 0U, 0U};
    ForwardPlusShaderBytecode shaders{};
    shaders.clusterBuild            = dummySpirv;
    shaders.clusterCull             = dummySpirv;
    shaders.depthPrepassVert        = dummySpirv;
    shaders.forwardPlusVert         = dummySpirv;
    shaders.forwardPlusFrag         = dummySpirv;
    shaders.forwardPlusBindlessVert = dummySpirv;
    shaders.forwardPlusBindlessFrag = dummySpirv;
    shaders.iblBrdfLut              = dummySpirv;
    shaders.iblEquirectToCube       = dummySpirv;
    shaders.iblIrradiance           = dummySpirv;
    shaders.iblPrefilter            = dummySpirv;
    shaders.shadowDepthVert         = dummySpirv;
    shaders.bloomDownsample         = dummySpirv;
    shaders.bloomUpsample           = dummySpirv;
    shaders.tonemapVert             = dummySpirv;
    shaders.tonemapFrag             = dummySpirv;

    ForwardPlusRendererConfig cfg{};
    cfg.width               = 320U;
    cfg.height              = 180U;
    cfg.outputFormat        = RhiFormat::RGBA8_SRGB;
    cfg.bloomMipCount       = 3U;
    cfg.enableGpuTimestamps = false;

    ForwardPlusRenderer renderer{};
    IX_TEST_CHECK(renderer.Initialize(*device, cfg, shaders));

    const MeshData cube = CreateUnitCubeMesh();
    const u32      meshId = renderer.RegisterMesh(cube);

    MaterialData nonEmissiveMat{};
    nonEmissiveMat.name           = "MatteSteel";
    nonEmissiveMat.emissiveFactor = Vec3{0.0f, 0.0f, 0.0f};
    const u32 nonEmissiveId = renderer.RegisterMaterial(nonEmissiveMat);

    MaterialData emissiveMat{};
    emissiveMat.name           = "BeaconEmissive";
    emissiveMat.emissiveFactor = Vec3{4.5f, 1.2f, 0.0f};
    const u32 emissiveId = renderer.RegisterMaterial(emissiveMat);

    Scene scene{};
    auto& reg = scene.GetRegistry();

    const Entity meshEnt = scene.CreateEntity("ChassisMesh");
    reg.emplace<MeshComponent>(meshEnt, MeshComponent{meshId, nonEmissiveId, cube.localBounds, true});

    const Entity beaconEnt = scene.CreateEntity("WarningBeacon");
    reg.emplace<MeshComponent>(beaconEnt, MeshComponent{meshId, emissiveId, cube.localBounds, true});

    const Entity sunEnt = scene.CreateEntity("MainSun");
    LightComponent sun{};
    sun.type        = LightType::Directional;
    sun.castShadows = true;
    sun.enabled     = true;
    reg.emplace<LightComponent>(sunEnt, sun);

    const Entity fillLightEnt = scene.CreateEntity("FillLightNoShadow");
    LightComponent fill{};
    fill.type        = LightType::Point;
    fill.castShadows = false;
    fill.enabled     = true;
    reg.emplace<LightComponent>(fillLightEnt, fill);

    const Entity disabledShadowEnt = scene.CreateEntity("DisabledShadowLight");
    LightComponent dis{};
    dis.type        = LightType::Directional;
    dis.castShadows = true;
    dis.enabled     = false;
    reg.emplace<LightComponent>(disabledShadowEnt, dis);

    ModuleAuditContext ctx{};
    ctx.activeScene     = &scene;
    ctx.activeSceneName = "scenes/test_audit.ixscene";
    ctx.renderer        = &renderer;
    ctx.iblEnabled      = true;
    ctx.telemetryActive = false;

    // Core -> required
    const ModuleAuditReport coreRep = AuditModuleRemoval(ProjectModuleFlags::Core, ctx);
    IX_TEST_CHECK(coreRep.isRequiredCore);
    IX_TEST_CHECK(coreRep.hasActiveUsage);

    // Render3D -> reports mesh and light entities (5 distinct entities total)
    const ModuleAuditReport r3dRep = AuditModuleRemoval(ProjectModuleFlags::Render3D, ctx);
    IX_TEST_CHECK(!r3dRep.isRequiredCore);
    IX_TEST_CHECK(r3dRep.hasActiveUsage);
    IX_TEST_CHECK(r3dRep.affectedEntityCount == 5U);
    IX_TEST_CHECK(r3dRep.references.size() == 5U);

    // CsmShadows -> reports ONLY enabled lights with castShadows == true (MainSun)
    const ModuleAuditReport csmRep = AuditModuleRemoval(ProjectModuleFlags::CsmShadows, ctx);
    IX_TEST_CHECK(csmRep.hasActiveUsage);
    IX_TEST_CHECK(csmRep.affectedEntityCount == 1U);
    IX_TEST_CHECK(csmRep.references.size() == 1U);
    IX_TEST_CHECK(csmRep.references[0].entityName == "MainSun");
    IX_TEST_CHECK(csmRep.references[0].entity == sunEnt);

    // BloomHdr -> detects WarningBeacon emissive material
    const ModuleAuditReport bloomRep = AuditModuleRemoval(ProjectModuleFlags::BloomHdr, ctx);
    IX_TEST_CHECK(bloomRep.hasActiveUsage);
    IX_TEST_CHECK(bloomRep.affectedEntityCount == 1U);
    IX_TEST_CHECK(bloomRep.references.size() == 1U);
    IX_TEST_CHECK(bloomRep.references[0].entityName == "WarningBeacon");

    // Zero emissive via UpdateMaterial -> BloomHdr must report NO false positives
    emissiveMat.emissiveFactor = Vec3{0.0f, 0.0f, 0.0f};
    IX_TEST_CHECK(renderer.UpdateMaterial(emissiveId, emissiveMat));
    const ModuleAuditReport bloomCleanRep = AuditModuleRemoval(ProjectModuleFlags::BloomHdr, ctx);
    IX_TEST_CHECK(!bloomCleanRep.hasActiveUsage);
    IX_TEST_CHECK(bloomCleanRep.affectedEntityCount == 0U);
    IX_TEST_CHECK(bloomCleanRep.references.empty());

    // EditorImPlot -> editor-only, no runtime active usage
    const ModuleAuditReport plotRep = AuditModuleRemoval(ProjectModuleFlags::EditorImPlot, ctx);
    IX_TEST_CHECK(!plotRep.isRequiredCore);
    IX_TEST_CHECK(!plotRep.hasActiveUsage);

    renderer.Shutdown();
    const RhiResourceStats stats = device->GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestPlaySessionControllerAdr013() {
    Scene editScene{};
    auto& reg = editScene.GetRegistry();

    const Entity chassis = editScene.CreateEntity("TruckChassis");
    reg.get<TransformComponent>(chassis).local.position = Vec3{1.0f, 2.0f, 3.0f};
    reg.emplace<MeshComponent>(chassis, MeshComponent{2U, 5U, AABB{Vec3{-0.5f}, Vec3{0.5f}}, true});

    const Entity wheel = editScene.CreateEntity("FrontWheel");
    reg.get<TransformComponent>(wheel).local.position = Vec3{0.0f, -1.0f, 1.5f};
    IX_TEST_CHECK(editScene.SetParent(wheel, chassis));

    const Entity cam = editScene.CreateEntity("MainCamera");
    reg.get<TransformComponent>(cam).local.position = Vec3{0.0f, 5.0f, 12.0f};
    CameraComponent cc{};
    cc.isPrimary = true;
    reg.emplace<CameraComponent>(cam, cc);

    editScene.UpdateWorldTransforms();

    SceneSerializationMetadata meta{};
    meta.proceduralPreset = "pbr5x5";
    meta.meshPrimitiveKinds.emplace_back(2U, "cube");

    PlaySessionController ctrl{};
    IX_TEST_CHECK(ctrl.GetState() == PlaySessionState::Editing);
    IX_TEST_CHECK(!ctrl.IsPlaying());

    std::string err{};
    IX_TEST_CHECK(ctrl.StartInMemoryPlay(editScene, meta, &err));
    IX_TEST_CHECK(ctrl.IsPlaying());
    IX_TEST_CHECK(!ctrl.GetSnapshotText().empty());

    // Mutate ephemeral play scene heavily: move, add, delete entities
    Scene& playScene = ctrl.GetPlayScene();
    IX_TEST_CHECK(playScene.GetEntityCount() == 3U);

    Entity playChassis = kNullEntity;
    for (const Entity e : playScene.GetRegistry().view<TagComponent>()) {
        if (std::string_view(playScene.GetRegistry().get<TagComponent>(e).name) == "TruckChassis") {
            playChassis = e;
            break;
        }
    }
    IX_TEST_CHECK(playChassis != kNullEntity);
    if (playChassis != kNullEntity) {
        playScene.GetRegistry().get<TransformComponent>(playChassis).local.position = Vec3{99.0f, 42.0f, -17.0f};
    }
    (void)playScene.CreateEntity("EphemeralProjectile_1");
    (void)playScene.CreateEntity("EphemeralProjectile_2");
    IX_TEST_CHECK(playScene.GetEntityCount() == 5U);

    // Also simulate stray edit corruption on editScene before Stop to ensure Stop restores exact snapshot
    editScene.DestroyEntity(wheel);
    IX_TEST_CHECK(editScene.GetEntityCount() == 2U);

    SceneSerializationMetadata restoredMeta{};
    IX_TEST_CHECK(ctrl.StopInMemoryPlay(editScene, &restoredMeta, &err));
    IX_TEST_CHECK(!ctrl.IsPlaying());
    IX_TEST_CHECK(ctrl.GetState() == PlaySessionState::Editing);
    IX_TEST_CHECK(editScene.GetEntityCount() == 3U);
    IX_TEST_CHECK(restoredMeta.proceduralPreset == "pbr5x5");

    Entity restoredChassis = kNullEntity;
    Entity restoredWheel   = kNullEntity;
    Entity restoredCam     = kNullEntity;
    for (const Entity e : editScene.GetRegistry().view<TagComponent>()) {
        const std::string_view name = editScene.GetRegistry().get<TagComponent>(e).name;
        if (name == "TruckChassis") restoredChassis = e;
        if (name == "FrontWheel")   restoredWheel   = e;
        if (name == "MainCamera")   restoredCam     = e;
    }

    IX_TEST_CHECK(restoredChassis != kNullEntity);
    IX_TEST_CHECK(restoredWheel != kNullEntity);
    IX_TEST_CHECK(restoredCam != kNullEntity);
    if (restoredChassis != kNullEntity && restoredWheel != kNullEntity) {
        const Vec3 pos = editScene.GetRegistry().get<TransformComponent>(restoredChassis).local.position;
        IX_TEST_CHECK(pos.x == 1.0f && pos.y == 2.0f && pos.z == 3.0f);
        IX_TEST_CHECK(editScene.GetRegistry().get<RelationshipComponent>(restoredWheel).parent == restoredChassis);
        const auto* mc = editScene.GetRegistry().try_get<MeshComponent>(restoredChassis);
        IX_TEST_CHECK(mc != nullptr && mc->meshAssetId == 2U && mc->materialAssetId == 5U);
    }
    if (restoredCam != kNullEntity) {
        const auto* restoredCc = editScene.GetRegistry().try_get<CameraComponent>(restoredCam);
        IX_TEST_CHECK(restoredCc != nullptr && restoredCc->isPrimary);
    }
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion EditorCore (ProjectManifest, ModuleAuditor & PlaySession) test suite...");

    TestProjectManifestTemplatesAndRoundTrip();
    TestModuleAuditorOnSceneAndRenderer();
    TestPlaySessionControllerAdr013();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL EDITOR CORE TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "EDITOR CORE TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
