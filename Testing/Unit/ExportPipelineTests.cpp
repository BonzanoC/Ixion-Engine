#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/editor/ExportPipeline.h"
#include "ixion/editor/ProjectManifest.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/SceneSerializer.h"
#include "ixion/platform/Process.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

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

u32 ComputeCrc32(const u8* data, usize len) noexcept {
    u32 crc = 0xFFFFFFFFU;
    for (usize i = 0U; i < len; ++i) {
        crc ^= data[i];
        for (u32 b = 0U; b < 8U; ++b) {
            crc = (crc & 1U) ? ((crc >> 1U) ^ 0xEDB88320U) : (crc >> 1U);
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

u32 ComputeAdler32(const u8* data, usize len) noexcept {
    u32 s1 = 1U;
    u32 s2 = 0U;
    for (usize i = 0U; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521U;
        s2 = (s2 + s1) % 65521U;
    }
    return (s2 << 16U) | s1;
}

void AppendBe32(std::vector<u8>& dst, u32 val) {
    dst.push_back(static_cast<u8>((val >> 24U) & 0xFFU));
    dst.push_back(static_cast<u8>((val >> 16U) & 0xFFU));
    dst.push_back(static_cast<u8>((val >> 8U) & 0xFFU));
    dst.push_back(static_cast<u8>(val & 0xFFU));
}

void AppendPngChunk(std::vector<u8>& dst, const char type[4], const std::vector<u8>& payload) {
    AppendBe32(dst, static_cast<u32>(payload.size()));
    const usize typeOffset = dst.size();
    dst.insert(dst.end(), type, type + 4);
    dst.insert(dst.end(), payload.begin(), payload.end());
    AppendBe32(dst, ComputeCrc32(dst.data() + typeOffset, 4U + payload.size()));
}

bool WritePng16x16(const std::filesystem::path& path) {
    constexpr u32 kW = 16U;
    constexpr u32 kH = 16U;

    std::vector<u8> png{0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU};
    std::vector<u8> ihdr{};
    AppendBe32(ihdr, kW);
    AppendBe32(ihdr, kH);
    ihdr.push_back(8U);
    ihdr.push_back(6U);
    ihdr.push_back(0U);
    ihdr.push_back(0U);
    ihdr.push_back(0U);
    AppendPngChunk(png, "IHDR", ihdr);

    std::vector<u8> raw{};
    raw.reserve(kH * (1U + kW * 4U));
    for (u32 y = 0U; y < kH; ++y) {
        raw.push_back(0U);
        for (u32 x = 0U; x < kW; ++x) {
            raw.push_back(static_cast<u8>((x * 16U) & 0xFFU));
            raw.push_back(static_cast<u8>((y * 16U) & 0xFFU));
            raw.push_back(140U);
            raw.push_back(255U);
        }
    }

    std::vector<u8> idat{};
    idat.push_back(0x78U);
    idat.push_back(0x01U);
    idat.push_back(0x01U);
    const u16 len  = static_cast<u16>(raw.size());
    const u16 nlen = static_cast<u16>(~len);
    idat.push_back(static_cast<u8>(len & 0xFFU));
    idat.push_back(static_cast<u8>((len >> 8U) & 0xFFU));
    idat.push_back(static_cast<u8>(nlen & 0xFFU));
    idat.push_back(static_cast<u8>((nlen >> 8U) & 0xFFU));
    idat.insert(idat.end(), raw.begin(), raw.end());
    AppendBe32(idat, ComputeAdler32(raw.data(), raw.size()));
    AppendPngChunk(png, "IDAT", idat);
    AppendPngChunk(png, "IEND", {});

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return ofs.good();
}

bool CreateTempGltfFixture(const std::filesystem::path& dir, std::filesystem::path& outGltfPath) {
    std::error_code ec{};
    std::filesystem::create_directories(dir, ec);

    if (!WritePng16x16(dir / "albedo.png")) {
        return false;
    }

    const MeshData sphere = CreateUvSphereMesh(24U, 48U, 0.5f);
    std::vector<f32> positions{};
    std::vector<f32> normals{};
    std::vector<f32> uvs{};
    positions.reserve(sphere.vertices.size() * 3U);
    normals.reserve(sphere.vertices.size() * 3U);
    uvs.reserve(sphere.vertices.size() * 2U);
    for (const Vertex3D& v : sphere.vertices) {
        positions.push_back(v.position.x);
        positions.push_back(v.position.y);
        positions.push_back(v.position.z);
        normals.push_back(v.normal.x);
        normals.push_back(v.normal.y);
        normals.push_back(v.normal.z);
        uvs.push_back(v.uv.x);
        uvs.push_back(v.uv.y);
    }

    const usize posBytes = positions.size() * sizeof(f32);
    const usize nrmBytes = normals.size() * sizeof(f32);
    const usize uvBytes  = uvs.size() * sizeof(f32);
    const usize idxBytes = sphere.indices.size() * sizeof(u32);
    const usize totBytes = posBytes + nrmBytes + uvBytes + idxBytes;

    {
        std::ofstream bin(dir / "mesh.bin", std::ios::binary | std::ios::trunc);
        if (!bin.is_open()) return false;
        bin.write(reinterpret_cast<const char*>(positions.data()), static_cast<std::streamsize>(posBytes));
        bin.write(reinterpret_cast<const char*>(normals.data()), static_cast<std::streamsize>(nrmBytes));
        bin.write(reinterpret_cast<const char*>(uvs.data()), static_cast<std::streamsize>(uvBytes));
        bin.write(reinterpret_cast<const char*>(sphere.indices.data()), static_cast<std::streamsize>(idxBytes));
        if (!bin.good()) return false;
    }

    outGltfPath = dir / "export_fixture.gltf";
    std::ofstream gltf(outGltfPath, std::ios::binary | std::ios::trunc);
    if (!gltf.is_open()) return false;
    gltf.imbue(std::locale::classic());
    gltf << std::setprecision(7);
    gltf << "{\n"
         << "  \"asset\": { \"version\": \"2.0\" },\n"
         << "  \"scene\": 0,\n"
         << "  \"scenes\": [ { \"nodes\": [0] } ],\n"
         << "  \"nodes\": [ { \"name\": \"ExportSphere\", \"mesh\": 0 } ],\n"
         << "  \"buffers\": [ { \"uri\": \"mesh.bin\", \"byteLength\": " << totBytes << " } ],\n"
         << "  \"bufferViews\": [\n"
         << "    { \"buffer\": 0, \"byteOffset\": 0, \"byteLength\": " << posBytes << " },\n"
         << "    { \"buffer\": 0, \"byteOffset\": " << posBytes << ", \"byteLength\": " << nrmBytes << " },\n"
         << "    { \"buffer\": 0, \"byteOffset\": " << (posBytes + nrmBytes) << ", \"byteLength\": " << uvBytes << " },\n"
         << "    { \"buffer\": 0, \"byteOffset\": " << (posBytes + nrmBytes + uvBytes) << ", \"byteLength\": " << idxBytes << " }\n"
         << "  ],\n"
         << "  \"accessors\": [\n"
         << "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": " << sphere.vertices.size()
         << ", \"type\": \"VEC3\", \"min\": [" << sphere.localBounds.min.x << "," << sphere.localBounds.min.y << "," << sphere.localBounds.min.z
         << "], \"max\": [" << sphere.localBounds.max.x << "," << sphere.localBounds.max.y << "," << sphere.localBounds.max.z << "] },\n"
         << "    { \"bufferView\": 1, \"componentType\": 5126, \"count\": " << sphere.vertices.size() << ", \"type\": \"VEC3\" },\n"
         << "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": " << sphere.vertices.size() << ", \"type\": \"VEC2\" },\n"
         << "    { \"bufferView\": 3, \"componentType\": 5125, \"count\": " << sphere.indices.size() << ", \"type\": \"SCALAR\" }\n"
         << "  ],\n"
         << "  \"images\": [ { \"uri\": \"albedo.png\" } ],\n"
         << "  \"textures\": [ { \"source\": 0 } ],\n"
         << "  \"materials\": [\n"
         << "    {\n"
         << "      \"name\": \"ExportFixtureMat\",\n"
         << "      \"pbrMetallicRoughness\": {\n"
         << "        \"baseColorTexture\": { \"index\": 0 },\n"
         << "        \"metallicFactor\": 0.2,\n"
         << "        \"roughnessFactor\": 0.5\n"
         << "      }\n"
         << "    }\n"
         << "  ],\n"
         << "  \"meshes\": [\n"
         << "    {\n"
         << "      \"name\": \"SphereMesh\",\n"
         << "      \"primitives\": [\n"
         << "        {\n"
         << "          \"attributes\": { \"POSITION\": 0, \"NORMAL\": 1, \"TEXCOORD_0\": 2 },\n"
         << "          \"indices\": 3,\n"
         << "          \"material\": 0\n"
         << "        }\n"
         << "      ]\n"
         << "    }\n"
         << "  ]\n"
         << "}\n";
    return gltf.good();
}

bool FileContains(const std::filesystem::path& path, const std::string& needle) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream oss{};
    oss << ifs.rdbuf();
    return oss.str().find(needle) != std::string::npos;
}

Scene BuildExportTestScene() {
    Scene scene{};
    auto& reg = scene.GetRegistry();

    const Entity sphereEnt = scene.CreateEntity("ExportSphere");
    reg.emplace<MeshComponent>(sphereEnt, MeshComponent{1U, 1U, AABB{Vec3{-0.5f, -0.5f, -0.5f}, Vec3{0.5f, 0.5f, 0.5f}}, true});

    const Entity sun = scene.CreateEntity("SunLight");
    LightComponent lc{};
    lc.type        = LightType::Directional;
    lc.color       = Vec3{1.0f, 0.96f, 0.90f};
    lc.intensity   = 3.0f;
    lc.castShadows = true;
    lc.enabled     = true;
    reg.emplace<LightComponent>(sun, lc);

    const Entity cam = scene.CreateEntity("MainCamera");
    reg.get<TransformComponent>(cam).local.position = Vec3{0.0f, 0.0f, 3.0f};
    CameraComponent cc{};
    (void)cc.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, 200.0f);
    cc.isPrimary = true;
    reg.emplace<CameraComponent>(cam, cc);

    scene.UpdateWorldTransforms();
    return scene;
}

void TestAdr010PreflightAndCMakeFlags() {
    IX_TEST_CHECK(!TargetRequiresDocker(ExportTargetPlatform::WindowsX64));
    IX_TEST_CHECK(!TargetRequiresDocker(ExportTargetPlatform::LinuxX64));
    IX_TEST_CHECK(TargetRequiresDocker(ExportTargetPlatform::EmbeddedLinuxArm64));

    const ProjectManifest indProj = MakeDefaultProjectManifest("QuarryTwin", {}, ProjectTemplate::Industrial3D);
    ExportConfig armCfg{};
    armCfg.target            = ExportTargetPlatform::EmbeddedLinuxArm64;
    armCfg.targetTier        = TierLevel::Tier1;
    armCfg.outputDirectory   = "exports/QuarryTwin_ARM64";
    armCfg.repoRootDirectory = IXION_REPO_ROOT_DIR;

    const std::vector<std::string> flags = BuildCMakeFlagsForExport(indProj, armCfg);
    auto hasFlag = [&flags](const std::string& f) {
        return std::find(flags.begin(), flags.end(), f) != flags.end();
    };
    IX_TEST_CHECK(hasFlag("-DIXION_BUILD_EDITOR=OFF"));
    IX_TEST_CHECK(hasFlag("-DIXION_BUILD_ASSET_BAKER=OFF"));
    IX_TEST_CHECK(hasFlag("-DIXION_BUILD_TESTS=OFF"));
    IX_TEST_CHECK(hasFlag("-DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-linux-gnu.cmake"));

    const ExportPreflightReport armPreflight = RunExportPreflight(indProj, armCfg, false);
    IX_TEST_CHECK(armPreflight.status == ExportRequirementStatus::Ready);
    IX_TEST_CHECK(armPreflight.requiresDocker);
    IX_TEST_CHECK(!armPreflight.dockerChecked);
    IX_TEST_CHECK(armPreflight.dockerCommandPreview.find("ixion/arm64-toolchain:0.1") != std::string::npos);
}

void TestWinToWinExportAndAutoDiscoveryLaunch() {
    const std::filesystem::path tmpRoot = std::filesystem::temp_directory_path() / "ixion_m65_export_tests";
    std::error_code ec{};
    std::filesystem::remove_all(tmpRoot, ec);

    std::filesystem::path gltfPath{};
    IX_TEST_CHECK(CreateTempGltfFixture(tmpRoot / "fixture", gltfPath));

    Scene scene = BuildExportTestScene();
    SceneSerializationMetadata meta{};
    meta.sourceGltf       = gltfPath.string();
    meta.proceduralPreset = "none";

    // 1. Win -> Win self-contained export (zero Docker)
    const ProjectManifest winProj = MakeDefaultProjectManifest("IndustrialWinDemo", {}, ProjectTemplate::Industrial3D);
    const std::filesystem::path winOut = tmpRoot / "export_win64";

    ExportConfig winCfg{};
    winCfg.target                 = ExportTargetPlatform::WindowsX64;
    winCfg.targetTier             = TierLevel::Tier2;
    winCfg.outputDirectory        = winOut;
    winCfg.runtimeBinaryPath      = IXION_RUNTIME_EXECUTABLE_PATH;
    winCfg.assetBakerPath         = IXION_ASSET_BAKER_EXECUTABLE_PATH;
    winCfg.shaderDirectory        = IXION_RENDER_SHADER_DIR;
    winCfg.repoRootDirectory      = IXION_REPO_ROOT_DIR;
    winCfg.maxTextureDim          = 2048U;
    winCfg.fastTextureCompression = true;
    winCfg.invokeDockerBuild      = false;

    const ExportResult winRes = ExportProject(winProj, scene, meta, winCfg);
    IX_TEST_CHECK(winRes.success);
    IX_TEST_CHECK(winRes.status == ExportRequirementStatus::Ready);
    IX_TEST_CHECK(winRes.copiedShaderCount >= 19U);
    IX_TEST_CHECK(std::filesystem::is_regular_file(winOut / "IxionRuntime.exe", ec));
    IX_TEST_CHECK(std::filesystem::is_regular_file(winOut / "ixion.cfg", ec));
    IX_TEST_CHECK(std::filesystem::is_regular_file(winOut / "assets.pak", ec));
    IX_TEST_CHECK(std::filesystem::is_regular_file(winOut / "scene.ixscene", ec));
    IX_TEST_CHECK(std::filesystem::is_regular_file(winOut / "export-manifest.ixexp", ec));
    IX_TEST_CHECK(std::filesystem::is_regular_file(winOut / "run.bat", ec));
    IX_TEST_CHECK(std::filesystem::is_directory(winOut / "shaders", ec));

    // Verify mmap .pak contents (manifest, embedded scene, baked mesh, BC7 texture)
    {
        PakArchive pak{};
        std::string pakErr{};
        IX_TEST_CHECK(pak.Open(winOut / "assets.pak", &pakErr));
        PakEntryView manifestEntry{};
        PakEntryView sceneEntry{};
        BakedMeshView meshView{};
        BakedTextureView texView{};
        IX_TEST_CHECK(pak.FindEntry("manifest.ixbake", manifestEntry));
        IX_TEST_CHECK(pak.FindEntry("scene/main.ixscene", sceneEntry));
        IX_TEST_CHECK(pak.ReadMeshView("meshes/prim_0.ixmesh", meshView));
        IX_TEST_CHECK(meshView.HasMeshletsAndLods());
        IX_TEST_CHECK(meshView.formatVersion == kIxMeshFormatVersionV2);
        IX_TEST_CHECK(meshView.lods.size() >= 3U);
        IX_TEST_CHECK(meshView.meshlets.size() > 10U);
        IX_TEST_CHECK(pak.ReadTextureView("textures/tex_0.ixtex", texView));
        IX_TEST_CHECK(texView.pixelFormat == IxTexPixelFormat::BC7_SRGB);
        pak.Close();
    }

    // Launch exported IxionRuntime.exe --max-frames=10 WITHOUT --scene= or --pak= (auto-discovery + Vulkan render!)
    {
        i32 exitCode = -1;
        const std::array<std::string, 1> runArgs{"--max-frames=10"};
        IX_TEST_CHECK(RunProcessAndWait(winOut / "IxionRuntime.exe", runArgs, exitCode, winOut, 30000U));
        IX_TEST_CHECK(exitCode == 0);
    }

    // Second launch verifying CLI flags (--primary-vertex --lod-debug --force-lod=2 --max-frames=5)
    {
        i32 exitCode = -1;
        const std::array<std::string, 4> runArgs{"--primary-vertex", "--lod-debug", "--force-lod=2", "--max-frames=5"};
        IX_TEST_CHECK(RunProcessAndWait(winOut / "IxionRuntime.exe", runArgs, exitCode, winOut, 30000U));
        IX_TEST_CHECK(exitCode == 0);
    }

    // 2. Modular trimming (Minimal2D -> Render3D OFF -> 0 shaders copied, no shaders/ folder)
    {
        const ProjectManifest minProj = MakeDefaultProjectManifest("MinimalHmi2D", {}, ProjectTemplate::Minimal2D);
        const std::filesystem::path minOut = tmpRoot / "export_minimal2d";
        ExportConfig minCfg = winCfg;
        minCfg.outputDirectory = minOut;
        minCfg.targetTier      = TierLevel::Tier0;

        const ExportResult minRes = ExportProject(minProj, scene, meta, minCfg);
        IX_TEST_CHECK(minRes.success);
        IX_TEST_CHECK(minRes.copiedShaderCount == 0U);
        IX_TEST_CHECK(!std::filesystem::exists(minOut / "shaders", ec));
        IX_TEST_CHECK(std::filesystem::is_regular_file(minOut / "assets.pak", ec));
        IX_TEST_CHECK(FileContains(minOut / "ixion.cfg", "tier=0"));
    }

    // 3. Embedded Linux ARM64 export (ASTC 6x6, invokeDockerBuild = false per ADR-010)
    {
        const std::filesystem::path armOut = tmpRoot / "export_arm64";
        ExportConfig armCfg{};
        armCfg.target                 = ExportTargetPlatform::EmbeddedLinuxArm64;
        armCfg.targetTier             = TierLevel::Tier1;
        armCfg.outputDirectory        = armOut;
        armCfg.assetBakerPath         = IXION_ASSET_BAKER_EXECUTABLE_PATH;
        armCfg.repoRootDirectory      = IXION_REPO_ROOT_DIR;
        armCfg.astcBlockSize          = "6x6";
        armCfg.maxTextureDim          = 1024U;
        armCfg.fastTextureCompression = true;
        armCfg.invokeDockerBuild      = false;

        const ExportResult armRes = ExportProject(winProj, scene, meta, armCfg);
        IX_TEST_CHECK(armRes.success);
        IX_TEST_CHECK(std::filesystem::is_regular_file(armOut / "assets.pak", ec));
        IX_TEST_CHECK(std::filesystem::is_regular_file(armOut / "run.sh", ec));
        IX_TEST_CHECK(std::filesystem::is_regular_file(armOut / "build-arm64-docker.bat", ec));
        IX_TEST_CHECK(FileContains(armOut / "ixion.cfg", "tier=1"));
        IX_TEST_CHECK(FileContains(armOut / "build-arm64-docker.bat", "ixion/arm64-toolchain:0.1"));

        PakArchive armPak{};
        std::string pakErr{};
        IX_TEST_CHECK(armPak.Open(armOut / "assets.pak", &pakErr));
        BakedMeshView armMeshView{};
        IX_TEST_CHECK(armPak.ReadMeshView("meshes/prim_0.ixmesh", armMeshView));
        IX_TEST_CHECK(armMeshView.HasMeshletsAndLods());
        IX_TEST_CHECK(armMeshView.formatVersion == kIxMeshFormatVersionV2);
        IX_TEST_CHECK(armMeshView.lods.size() >= 3U);
        IX_TEST_CHECK(armMeshView.meshlets.size() > 10U);
        BakedTextureView astcTex{};
        IX_TEST_CHECK(armPak.ReadTextureView("textures/tex_0.ixtex", astcTex));
        IX_TEST_CHECK(astcTex.pixelFormat == IxTexPixelFormat::ASTC_6x6_SRGB);
        armPak.Close();
    }

    std::filesystem::remove_all(tmpRoot, ec);
    IX_TEST_CHECK(!std::filesystem::exists(tmpRoot, ec));
}

void TestProceduralExportPacksMaterialTable() {
    const std::filesystem::path tmpRoot = std::filesystem::temp_directory_path() / "ixion_m65_procedural_mat_export";
    std::error_code ec{};
    std::filesystem::remove_all(tmpRoot, ec);

    // Build a procedural scene with shifted material IDs (simulating post-reset/live-edited Editor state)
    Scene scene{};
    auto& reg = scene.GetRegistry();

    const Entity floorEnt = scene.CreateEntity("FloorPlane");
    reg.emplace<MeshComponent>(floorEnt, MeshComponent{3U, 61U, AABB{Vec3{-12.0f, 0.0f, -12.0f}, Vec3{12.0f, 0.0f, 12.0f}}, true});

    const Entity sphereEnt = scene.CreateEntity("PbrSphere_Edited");
    reg.get<TransformComponent>(sphereEnt).local.position = Vec3{0.0f, 0.65f, 0.0f};
    reg.emplace<MeshComponent>(sphereEnt, MeshComponent{1U, 62U, AABB{Vec3{-0.5f}, Vec3{0.5f}}, true});

    const Entity postEnt = scene.CreateEntity("HdrEmissivePost_0");
    reg.get<TransformComponent>(postEnt).local.position = Vec3{2.5f, 1.1f, -1.5f};
    reg.get<TransformComponent>(postEnt).local.scale    = Vec3{0.45f, 2.2f, 0.45f};
    reg.emplace<MeshComponent>(postEnt, MeshComponent{2U, 63U, AABB{Vec3{-0.5f}, Vec3{0.5f}}, true});

    const Entity sunEnt = scene.CreateEntity("SunLight");
    LightComponent sun{};
    sun.type        = LightType::Directional;
    sun.color       = Vec3{1.0f, 0.96f, 0.90f};
    sun.intensity   = 3.0f;
    sun.castShadows = true;
    sun.enabled     = true;
    reg.emplace<LightComponent>(sunEnt, sun);

    const Entity camEnt = scene.CreateEntity("MainCamera");
    reg.get<TransformComponent>(camEnt).local.position = Vec3{0.0f, 3.0f, 8.0f};
    CameraComponent cc{};
    (void)cc.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, 200.0f);
    cc.isPrimary = true;
    reg.emplace<CameraComponent>(camEnt, cc);

    scene.UpdateWorldTransforms();

    SceneSerializationMetadata meta{};
    meta.sourceGltf.clear();
    meta.proceduralPreset = "pbr5x5";
    meta.meshPrimitiveKinds.emplace_back(1U, "sphere");
    meta.meshPrimitiveKinds.emplace_back(2U, "cube");
    meta.meshPrimitiveKinds.emplace_back(3U, "plane");

    SerializedMaterialEntry floorMat{};
    floorMat.materialAssetId   = 61U;
    floorMat.name              = "FloorDielectric";
    floorMat.baseColorFactor   = Vec4{0.85f, 0.87f, 0.90f, 1.0f};
    floorMat.metallicFactor    = 0.0f;
    floorMat.roughnessFactor   = 0.72f;
    floorMat.proceduralTexture = "checkerboard";

    SerializedMaterialEntry sphereMat{};
    sphereMat.materialAssetId   = 62U;
    sphereMat.name              = "PbrSphere_Edited";
    sphereMat.baseColorFactor   = Vec4{0.25f, 0.65f, 0.95f, 1.0f};
    sphereMat.metallicFactor    = 0.92f;
    sphereMat.roughnessFactor   = 0.14f;
    sphereMat.proceduralTexture = "none";

    SerializedMaterialEntry postMat{};
    postMat.materialAssetId   = 63U;
    postMat.name              = "HdrEmissivePost_0";
    postMat.baseColorFactor   = Vec4{0.15f, 0.15f, 0.15f, 1.0f};
    postMat.emissiveFactor    = Vec3{6.0f, 3.5f, 1.5f};
    postMat.metallicFactor    = 0.0f;
    postMat.roughnessFactor   = 0.40f;
    postMat.proceduralTexture = "none";

    meta.materials.push_back(floorMat);
    meta.materials.push_back(sphereMat);
    meta.materials.push_back(postMat);

    const ProjectManifest proj = MakeDefaultProjectManifest("ProceduralPbrDemo", {}, ProjectTemplate::Industrial3D);
    const std::filesystem::path outDir = tmpRoot / "export_proc_win64";

    ExportConfig cfg{};
    cfg.target            = ExportTargetPlatform::WindowsX64;
    cfg.targetTier        = TierLevel::Tier2;
    cfg.outputDirectory   = outDir;
    cfg.runtimeBinaryPath = IXION_RUNTIME_EXECUTABLE_PATH;
    cfg.assetBakerPath    = IXION_ASSET_BAKER_EXECUTABLE_PATH;
    cfg.shaderDirectory   = IXION_RENDER_SHADER_DIR;
    cfg.repoRootDirectory = IXION_REPO_ROOT_DIR;
    cfg.invokeDockerBuild = false;

    const ExportResult res = ExportProject(proj, scene, meta, cfg);
    IX_TEST_CHECK(res.success);
    IX_TEST_CHECK(res.status == ExportRequirementStatus::Ready);
    IX_TEST_CHECK(std::filesystem::is_regular_file(outDir / "assets.pak", ec));

    // Verify assets.pak embeds scene/main.ixscene with full [material.*] table
    {
        PakArchive pak{};
        std::string pakErr{};
        IX_TEST_CHECK(pak.Open(outDir / "assets.pak", &pakErr));

        PakEntryView sceneEntry{};
        IX_TEST_CHECK(pak.FindEntry("scene/main.ixscene", sceneEntry));
        IX_TEST_CHECK(!sceneEntry.bytes.empty());

        const std::string_view sceneSv(
            reinterpret_cast<const char*>(sceneEntry.bytes.data()),
            sceneEntry.bytes.size());
        Scene                      pakScene{};
        SceneSerializationMetadata pakMeta{};
        std::string                parseErr{};
        IX_TEST_CHECK(DeserializeSceneFromString(sceneSv, pakScene, &pakMeta, &parseErr));
        IX_TEST_CHECK(pakMeta.proceduralPreset == "pbr5x5");
        IX_TEST_CHECK(pakMeta.materials.size() == 3U);

        const SerializedMaterialEntry* mFloor = pakMeta.FindMaterial(61U);
        IX_TEST_CHECK(mFloor != nullptr);
        if (mFloor != nullptr) {
            IX_TEST_CHECK(mFloor->proceduralTexture == "checkerboard");
            IX_TEST_CHECK(std::fabs(mFloor->roughnessFactor - 0.72f) < 1e-4f);
        }

        const SerializedMaterialEntry* mSphere = pakMeta.FindMaterial(62U);
        IX_TEST_CHECK(mSphere != nullptr);
        if (mSphere != nullptr) {
            IX_TEST_CHECK(std::fabs(mSphere->metallicFactor - 0.92f) < 1e-4f);
            IX_TEST_CHECK(std::fabs(mSphere->roughnessFactor - 0.14f) < 1e-4f);
            IX_TEST_CHECK(mSphere->proceduralTexture == "none");
        }

        const SerializedMaterialEntry* mPost = pakMeta.FindMaterial(63U);
        IX_TEST_CHECK(mPost != nullptr);
        if (mPost != nullptr) {
            IX_TEST_CHECK(std::fabs(mPost->emissiveFactor.x - 6.0f) < 1e-3f);
            IX_TEST_CHECK(std::fabs(mPost->emissiveFactor.y - 3.5f) < 1e-3f);
            IX_TEST_CHECK(std::fabs(mPost->emissiveFactor.z - 1.5f) < 1e-3f);
        }

        pak.Close();
    }

    // Launch exported IxionRuntime.exe with auto-discovery of assets.pak (10 Vulkan frames)
    {
        i32 exitCode = -1;
        const std::array<std::string, 1> runArgs{"--max-frames=10"};
        IX_TEST_CHECK(RunProcessAndWait(outDir / "IxionRuntime.exe", runArgs, exitCode, outDir, 30000U));
        IX_TEST_CHECK(exitCode == 0);
    }

    std::filesystem::remove_all(tmpRoot, ec);
    IX_TEST_CHECK(!std::filesystem::exists(tmpRoot, ec));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion ExportPipeline (Win->Win & Embedded ARM64 ADR-010) test suite...");

    TestAdr010PreflightAndCMakeFlags();
    TestWinToWinExportAndAutoDiscoveryLaunch();
    TestProceduralExportPacksMaterialTable();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL EXPORT PIPELINE TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "EXPORT PIPELINE TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
