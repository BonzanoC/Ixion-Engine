#include "ixion/core/Capabilities.h"
#include "ixion/core/LinearAllocator.h"
#include "ixion/core/Log.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/engine/PakArchive.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/ScenePicking.h"
#include "ixion/engine/SceneSerializer.h"
#include "ixion/modulehost/ModuleHost.h"
#include "ixion/platform/Process.h"
#include "ixion/platform/Window.h"
#include "ixion/rhi/IRhiDevice.h"
#include "SampleModule.h"

#if defined(IXION_RUNTIME_HAS_RENDERER)
    #include "ixion/engine/AssetLoader.h"
    #include "ixion/engine/Material.h"
    #include "ixion/engine/MeshComponent.h"
    #include "ixion/engine/MeshData.h"
    #include "ixion/render/ForwardPlusRenderer.h"
    #include <algorithm>
    #include <unordered_map>
    #include <vector>
#endif

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>

using namespace ixion;

namespace {

struct RuntimeArgs {
    bool        headless    = false;
    bool        playSession = false;
    u64         maxFrames   = 0; // 0 = unlimited
    const char* configPath  = nullptr;
    const char* scenePath   = nullptr;
    const char* pakPath     = nullptr;
};

RuntimeArgs ParseRuntimeArgs(int argc, char** argv) noexcept {
    RuntimeArgs args{};
    constexpr const char* kMaxFramesPrefix = "--max-frames=";
    constexpr const char* kConfigPrefix    = "--config=";
    constexpr const char* kScenePrefix     = "--scene=";
    constexpr const char* kPakPrefix       = "--pak=";
    const usize maxFramesLen               = std::strlen(kMaxFramesPrefix);
    const usize configLen                  = std::strlen(kConfigPrefix);
    const usize sceneLen                   = std::strlen(kScenePrefix);
    const usize pakLen                     = std::strlen(kPakPrefix);

    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        if (std::strcmp(argv[i], "--headless") == 0) {
            args.headless = true;
        } else if (std::strcmp(argv[i], "--play-session") == 0) {
            args.playSession = true;
        } else if (std::strncmp(argv[i], kMaxFramesPrefix, maxFramesLen) == 0) {
            char* endPtr = nullptr;
            const unsigned long long parsed = std::strtoull(argv[i] + maxFramesLen, &endPtr, 10);
            if (endPtr != (argv[i] + maxFramesLen) && *endPtr == '\0') {
                args.maxFrames = static_cast<u64>(parsed);
            }
        } else if (std::strncmp(argv[i], kConfigPrefix, configLen) == 0) {
            args.configPath = argv[i] + configLen;
        } else if (std::strncmp(argv[i], kScenePrefix, sceneLen) == 0) {
            args.scenePath = argv[i] + sceneLen;
        } else if (std::strncmp(argv[i], kPakPrefix, pakLen) == 0) {
            args.pakPath = argv[i] + pakLen;
        }
    }

    return args;
}

#if defined(IXION_RUNTIME_HAS_RENDERER)
bool PakHasBakedMeshManifest(const PakArchive& pak) noexcept {
    PakEntryView entry{};
    if (!pak.FindEntry("manifest.ixbake", entry) || entry.bytes.empty()) {
        return false;
    }
    const std::string_view sv(reinterpret_cast<const char*>(entry.bytes.data()), entry.bytes.size());
    const usize pos = sv.find("mesh_count=");
    if (pos == std::string_view::npos) {
        return false;
    }
    const usize valStart = pos + 11U;
    return valStart < sv.size() && sv[valStart] >= '1' && sv[valStart] <= '9';
}

void LoadEnvironmentOrFallbackSky(ForwardPlusRenderer& renderer,
                                  const SceneSerializationMetadata& meta) noexcept {
    bool hdrLoaded = false;
    if (!meta.environmentHdr.empty()) {
        HdrImageData hdr{};
        std::string  hdrErr{};
        if (LoadHdrImageFromFile(meta.environmentHdr, hdr, &hdrErr)) {
            hdrLoaded = renderer.SetEnvironmentHdr(hdr);
        } else {
            IX_LOG_WARN("Runtime", "Failed to load environment HDR '%s': %s",
                        meta.environmentHdr.c_str(), hdrErr.c_str());
        }
    }
    if (!hdrLoaded) {
        (void)renderer.SetEnvironmentHdr(CreateProceduralSkyHdrImage(512U, 256U, Vec3{0.45f, 0.80f, 0.35f}));
    }
}

void ReconstructSceneRenderAssets(ForwardPlusRenderer& renderer,
                                  Scene& scene,
                                  const SceneSerializationMetadata& meta,
                                  const PakArchive* pakArchive,
                                  const TierPolicy& tierPolicy) noexcept {
    const MeshData primSphere = CreateUvSphereMesh(24U, 32U, 0.5f);
    const MeshData primCube   = CreateUnitCubeMesh();
    const MeshData primPlane  = CreatePlaneMesh(24.0f, 24.0f, 8.0f);

    u32 sphereMeshId = 0U;
    u32 cubeMeshId   = 0U;
    u32 planeMeshId  = 0U;
    std::unordered_map<u32, u32> materialIdRemap{};

    const bool useBakedPakAssets = (pakArchive != nullptr && pakArchive->IsOpen() && PakHasBakedMeshManifest(*pakArchive));
    if (useBakedPakAssets) {
        u32 totalMipSkips = 0U;
        const GltfUploadResult pakRes = renderer.UploadBakedPakScene(*pakArchive, tierPolicy, &totalMipSkips);
        IX_LOG_INFO("Runtime",
                    "Uploaded baked .pak assets | success=%s | meshes=%u | textures=%u | materials=%u | mipSkips=%u",
                    pakRes.success ? "YES" : "NO",
                    pakRes.uploadedMeshes,
                    pakRes.uploadedTextures,
                    pakRes.uploadedMaterials,
                    totalMipSkips);

        // Register built-in primitives after baked meshes for any primitiveKind fallback entities
        sphereMeshId = renderer.RegisterMesh(primSphere);
        cubeMeshId   = renderer.RegisterMesh(primCube);
        planeMeshId  = renderer.RegisterMesh(primPlane);
    } else {
        // 1. Built-in primitive meshes in deterministic order:
        //    ID 1 = sphere, ID 2 = cube, ID 3 = plane
        sphereMeshId = renderer.RegisterMesh(primSphere);
        cubeMeshId   = renderer.RegisterMesh(primCube);
        planeMeshId  = renderer.RegisterMesh(primPlane);

        // 2. Reconstruct serialized material table if present (preserves checkerboard, PBR edits, emissives, and IDs)
        if (!meta.materials.empty()) {
            std::vector<SerializedMaterialEntry> sortedMats = meta.materials;
            std::sort(sortedMats.begin(), sortedMats.end(),
                      [](const SerializedMaterialEntry& a, const SerializedMaterialEntry& b) {
                          return a.materialAssetId < b.materialAssetId;
                      });

            u32  checkerSlot     = BindlessMaterialRegistry::kDefaultWhiteSlot;
            bool checkerUploaded = false;

            for (const SerializedMaterialEntry& entry : sortedMats) {
                if (entry.materialAssetId == 0U) {
                    continue;
                }

                u32 baseColorSlot = BindlessMaterialRegistry::kDefaultWhiteSlot;
                const bool useChecker = (entry.proceduralTexture == "checkerboard");
                if (useChecker) {
                    if (!checkerUploaded) {
                        const ImageData checkerImg = CreateCheckerboardImage(256U, 256U, 32U);
                        const u32 slot = renderer.RegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "FloorChecker");
                        if (slot != kInvalidBindlessSlot) {
                            checkerSlot = slot;
                        }
                        checkerUploaded = true;
                    }
                    baseColorSlot = checkerSlot;
                }

                MaterialData mat{};
                mat.name              = entry.name.empty()
                                            ? ("Material_" + std::to_string(entry.materialAssetId))
                                            : entry.name;
                mat.baseColorFactor   = entry.baseColorFactor;
                mat.metallicFactor    = entry.metallicFactor;
                mat.roughnessFactor   = entry.roughnessFactor;
                mat.emissiveFactor    = entry.emissiveFactor;
                mat.occlusionStrength = entry.occlusionStrength;
                mat.alphaMode         = entry.alphaMode;
                mat.alphaCutoff       = entry.alphaCutoff;
                mat.doubleSided       = entry.doubleSided;

                const u32 registeredId = renderer.RegisterMaterial(mat, baseColorSlot);
                if (registeredId > 0U) {
                    if (useChecker) {
                        (void)renderer.SetMaterialProceduralTexture(registeredId, ProceduralTextureKind::Checkerboard);
                    }
                    materialIdRemap[entry.materialAssetId] = registeredId;
                }
            }

            IX_LOG_INFO("Runtime",
                        "Reconstructed %zu serialized materials from .ixscene | checkerboard=%s",
                        materialIdRemap.size(),
                        checkerUploaded ? "YES" : "NO");
        } else if (meta.proceduralPreset == "pbr5x5") {
            // Legacy fallback when .ixscene has no [material.*] table
            const ImageData checkerImg  = CreateCheckerboardImage(256U, 256U, 32U);
            const u32       checkerSlot = renderer.RegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "FloorChecker");
            MaterialData    floorMat{};
            floorMat.name            = "FloorDielectric";
            floorMat.baseColorFactor = Vec4{0.85f, 0.87f, 0.90f, 1.0f};
            floorMat.metallicFactor  = 0.0f;
            floorMat.roughnessFactor = 0.72f;
            const u32 floorMatId = renderer.RegisterMaterial(floorMat, checkerSlot);
            if (floorMatId > 0U) {
                (void)renderer.SetMaterialProceduralTexture(floorMatId, ProceduralTextureKind::Checkerboard);
            }

            constexpr u32 kGrid = 5U;
            for (u32 row = 0U; row < kGrid; ++row) {
                const f32 roughness = 0.08f + (0.87f * static_cast<f32>(row)) / static_cast<f32>(kGrid - 1U);
                for (u32 col = 0U; col < kGrid; ++col) {
                    const f32 metallic = static_cast<f32>(col) / static_cast<f32>(kGrid - 1U);

                    MaterialData m{};
                    m.name            = "PbrSphere_" + std::to_string(row) + "_" + std::to_string(col);
                    m.baseColorFactor = Vec4{0.92f - 0.15f * metallic,
                                             0.68f + 0.12f * metallic,
                                             0.34f + 0.25f * (1.0f - metallic),
                                             1.0f};
                    m.metallicFactor  = metallic;
                    m.roughnessFactor = roughness;
                    (void)renderer.RegisterMaterial(m);
                }
            }

            const std::array<Vec3, 4> postEmissions{{
                Vec3{6.0f, 3.5f, 1.5f},
                Vec3{1.5f, 5.0f, 6.0f},
                Vec3{5.5f, 1.5f, 4.5f},
                Vec3{2.0f, 6.0f, 2.5f}
            }};
            for (u32 i = 0U; i < 4U; ++i) {
                MaterialData em{};
                em.name            = "HdrEmissivePost_" + std::to_string(i);
                em.baseColorFactor = Vec4{0.15f, 0.15f, 0.15f, 1.0f};
                em.emissiveFactor  = postEmissions[i];
                em.metallicFactor  = 0.0f;
                em.roughnessFactor = 0.4f;
                (void)renderer.RegisterMaterial(em);
            }
        }

        // 3. Upload external glTF meshes/materials if referenced by scene metadata
        if (!meta.sourceGltf.empty()) {
            GltfSceneData gltfScene{};
            std::string   gltfErr{};
            if (LoadGltfSceneFromFile(meta.sourceGltf, gltfScene, &gltfErr)) {
                const GltfUploadResult upload = renderer.UploadGltfSceneAssets(gltfScene);
                if (!upload.success) {
                    IX_LOG_WARN("Runtime", "Failed to upload glTF assets from '%s'.", meta.sourceGltf.c_str());
                }
            } else {
                IX_LOG_WARN("Runtime", "Failed to load glTF '%s': %s", meta.sourceGltf.c_str(), gltfErr.c_str());
            }
        }
    }

    // Rebind primitiveKind fallbacks and sanitize out-of-range asset IDs
    const u32 maxMeshId = renderer.GetMeshCount();
    const u32 maxMatId  = renderer.GetMaterialCount();
    auto&     reg       = scene.GetRegistry();
    auto      meshView  = reg.view<MeshComponent>();

    for (const Entity entity : meshView) {
        auto& mesh = meshView.get<MeshComponent>(entity);
        const std::string_view kind = meta.FindEntityPrimitiveKind(entity);
        if (mesh.meshAssetId == 0U || mesh.meshAssetId > maxMeshId) {
            if (kind == "sphere") {
                mesh.meshAssetId = sphereMeshId;
                if (!mesh.localBounds.IsValid()) {
                    mesh.localBounds = primSphere.localBounds;
                }
            } else if (kind == "cube") {
                mesh.meshAssetId = cubeMeshId;
                if (!mesh.localBounds.IsValid()) {
                    mesh.localBounds = primCube.localBounds;
                }
            } else if (kind == "plane") {
                mesh.meshAssetId = planeMeshId;
                if (!mesh.localBounds.IsValid()) {
                    mesh.localBounds = primPlane.localBounds;
                }
            }
        }
        if (!materialIdRemap.empty()) {
            if (const auto it = materialIdRemap.find(mesh.materialAssetId); it != materialIdRemap.end()) {
                mesh.materialAssetId = it->second;
            }
        }
        if (mesh.materialAssetId >= maxMatId) {
            mesh.materialAssetId = 0U;
        }
    }

    LoadEnvironmentOrFallbackSky(renderer, meta);
}

std::filesystem::path ResolveRuntimeShaderDir(const std::filesystem::path& exeDir) noexcept {
    if (!exeDir.empty()) {
        std::error_code ec{};
        const std::filesystem::path localShaders = exeDir / "shaders";
        if (std::filesystem::is_directory(localShaders, ec)) {
            return localShaders;
        }
    }
    return std::filesystem::path(IXION_RENDER_SHADER_DIR);
}
#endif

} // namespace

int main(int argc, char** argv) {
    const RuntimeArgs runtimeArgs = ParseRuntimeArgs(argc, argv);

    IX_LOG_INFO("Runtime", "Ixion Runtime starting...");

    // Resolve exported-package assets strictly relative to executable directory (never current_path)
    const std::filesystem::path exeDir = GetCurrentExecutableDirectory();

    // 1. Platform & Hardware probe
    const PlatformInfo platformInfo = DetectPlatformInfo(runtimeArgs.headless);
    HardwareCapabilities hw         = ProbeHardwareCapabilities();

    TierConfigOverride tierOverride{};
    std::filesystem::path resolvedConfigPath{};
    if (runtimeArgs.configPath != nullptr && runtimeArgs.configPath[0] != '\0') {
        resolvedConfigPath = runtimeArgs.configPath;
    } else if (!exeDir.empty()) {
        std::error_code ec{};
        const std::filesystem::path autoCfg = exeDir / "ixion.cfg";
        if (std::filesystem::is_regular_file(autoCfg, ec)) {
            resolvedConfigPath = autoCfg;
        }
    }

    if (!resolvedConfigPath.empty()) {
        const std::string cfgStr = resolvedConfigPath.string();
        if (!LoadTierOverrideFromFile(cfgStr.c_str(), tierOverride)) {
            IX_LOG_WARN("Runtime", "Could not load config file '%s'; continuing with defaults/CLI.",
                        cfgStr.c_str());
        }
    }
    (void)ParseTierOverrideFromArgs(argc, argv, tierOverride);

    const bool useHeadless = runtimeArgs.headless || !platformInfo.hasDisplay;

    // Optional .pak mounting (explicit --pak= or auto-discovered <exeDir>/assets.pak)
    std::filesystem::path resolvedPakPath{};
    if (runtimeArgs.pakPath != nullptr && runtimeArgs.pakPath[0] != '\0') {
        resolvedPakPath = runtimeArgs.pakPath;
    } else if (!exeDir.empty()) {
        std::error_code ec{};
        const std::filesystem::path autoPak = exeDir / "assets.pak";
        if (std::filesystem::is_regular_file(autoPak, ec)) {
            resolvedPakPath = autoPak;
        }
    }

    PakArchive pakArchive{};
    if (!resolvedPakPath.empty()) {
        std::string pakErr{};
        if (!pakArchive.Open(resolvedPakPath, &pakErr)) {
            IX_LOG_ERROR("Runtime", "Failed to mount .pak archive '%s': %s",
                         resolvedPakPath.string().c_str(), pakErr.c_str());
            return 1;
        }
        IX_LOG_INFO("Runtime", "Mounted .pak archive '%s' | pakEntries=%u",
                    resolvedPakPath.string().c_str(),
                    pakArchive.GetEntryCount());
    }

    // Scene loading: explicit --scene= -> embedded scene/main.ixscene in .pak -> <exeDir>/scene.ixscene
    Scene                      scene{};
    SceneSerializationMetadata sceneMeta{};
    bool                       sceneLoadedFromFile = false;
    bool                       initialHasMainCam   = true;

    if (runtimeArgs.scenePath != nullptr && runtimeArgs.scenePath[0] != '\0') {
        std::string loadErr{};
        if (!LoadSceneFromFile(runtimeArgs.scenePath, scene, &sceneMeta, &loadErr)) {
            IX_LOG_ERROR("Runtime", "Failed to load scene '%s': %s", runtimeArgs.scenePath, loadErr.c_str());
            return 1;
        }
        sceneLoadedFromFile = true;
    } else if (pakArchive.IsOpen()) {
        PakEntryView embeddedScene{};
        if (pakArchive.FindEntry("scene/main.ixscene", embeddedScene) && !embeddedScene.bytes.empty()) {
            std::string loadErr{};
            const std::string_view sceneSv(
                reinterpret_cast<const char*>(embeddedScene.bytes.data()),
                embeddedScene.bytes.size());
            if (!DeserializeSceneFromString(sceneSv, scene, &sceneMeta, &loadErr)) {
                IX_LOG_ERROR("Runtime", "Failed to parse embedded scene/main.ixscene: %s", loadErr.c_str());
                return 1;
            }
            sceneLoadedFromFile = true;
        }
    }

    if (!sceneLoadedFromFile && !exeDir.empty()) {
        std::error_code ec{};
        const std::filesystem::path autoScene = exeDir / "scene.ixscene";
        if (std::filesystem::is_regular_file(autoScene, ec)) {
            std::string loadErr{};
            if (!LoadSceneFromFile(autoScene, scene, &sceneMeta, &loadErr)) {
                IX_LOG_ERROR("Runtime", "Failed to load auto-discovered scene '%s': %s",
                             autoScene.string().c_str(), loadErr.c_str());
                return 1;
            }
            sceneLoadedFromFile = true;
        }
    }

    if (sceneLoadedFromFile) {
        Camera probeCam{};
        initialHasMainCam = ResolvePrimarySceneCamera(scene, 16.0f / 9.0f, probeCam);
        IX_LOG_INFO("Runtime", "Scene ready | entities=%zu | preset=%s | mainCamera=%s",
                    scene.GetEntityCount(),
                    sceneMeta.proceduralPreset.c_str(),
                    initialHasMainCam ? "YES" : "NO");
    }

    // 2. RHI Device (Null in headless/ARM64 Level-1; Vulkan on desktop display)
    RhiDeviceDesc rhiDesc{};
    rhiDesc.preferredBackend  = useHeadless ? RhiBackend::Null : RhiBackend::Vulkan;
    rhiDesc.appName           = runtimeArgs.playSession ? "Ixion Runtime [Play]" : "Ixion Engine Runtime";
#if defined(NDEBUG)
    rhiDesc.enableValidation  = false;
#else
    rhiDesc.enableValidation  = true;
#endif
    rhiDesc.preferDiscreteGpu = true;

    auto rhiDevice = CreateRhiDevice(rhiDesc);
    if (!rhiDevice) {
        IX_LOG_ERROR("Runtime", "Failed to initialize RHI device.");
        return 1;
    }

    // Feed GPU capabilities into Core/Capabilities before resolving TierPolicy (ADR-004)
    hw.gpu = rhiDevice->GetGpuCapabilities();
    const TierPolicy tierPolicy = ResolveTierPolicy(hw, tierOverride);
    LogCapabilitiesSummary(hw, tierPolicy);

    // 3. MemoryBudget & Frame Scratch Allocator
    MemoryBudget memoryBudget{};
    ApplyTierPolicyToMemoryBudget(tierPolicy, memoryBudget);

    LinearAllocator frameAllocator(Kilobytes(256), &memoryBudget);
    if (!frameAllocator.IsValid()) {
        IX_LOG_ERROR("Runtime", "Failed to allocate 256 KB frame scratch arena under active MemoryBudget.");
        return 1;
    }

    // 4. Platform Window & Optional Swapchain
    IX_LOG_INFO("Runtime", "Platform: OS=%s | Detected WSI=%s | Active WSI=%s",
                ToString(platformInfo.os),
                ToString(platformInfo.detectedWsi),
                ToString(platformInfo.activeWsi));

    std::string windowTitle = "Ixion Engine Runtime (ESC to exit)";
    if (runtimeArgs.playSession) {
        windowTitle = initialHasMainCam
                          ? "Ixion Runtime [Play]"
                          : "Ixion Runtime [Play] - No Main Camera in Scene";
    } else if (sceneLoadedFromFile) {
        windowTitle = initialHasMainCam
                          ? "Ixion Engine Runtime"
                          : "Ixion Engine Runtime - No Main Camera in Scene";
    }

    WindowDesc windowDesc{};
    windowDesc.title     = windowTitle.c_str();
    windowDesc.width     = 1280;
    windowDesc.height    = 720;
    windowDesc.resizable = true;
    windowDesc.headless  = useHeadless;

    auto window = CreatePlatformWindow(windowDesc);
    if (!window) {
        IX_LOG_ERROR("Runtime", "Failed to initialize platform window.");
        return 1;
    }

    std::unique_ptr<IRhiSwapchain> swapchain{};
    if (!useHeadless) {
        RhiSwapchainDesc scDesc{};
        scDesc.windowHandle    = window->GetNativeHandle();
        scDesc.width           = window->GetWidth();
        scDesc.height          = window->GetHeight();
        scDesc.presentMode     = RhiPresentMode::Fifo;
        scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;

        swapchain = rhiDevice->CreateSwapchain(scDesc);
        if (!swapchain) {
            IX_LOG_ERROR("Runtime", "Failed to initialize RHI swapchain.");
            return 1;
        }
    }

#if defined(IXION_RUNTIME_HAS_RENDERER)
    std::unique_ptr<ForwardPlusRenderer> sceneRenderer{};
    ForwardPlusFrameConfig               frameConfig{};

    if (!useHeadless && sceneLoadedFromFile && swapchain != nullptr) {
        const std::filesystem::path shaderDir = ResolveRuntimeShaderDir(exeDir);
        ForwardPlusShaderStorage shaders{};
        std::string              shaderErr{};
        if (!LoadForwardPlusShadersFromDirectory(shaderDir, shaders, &shaderErr)) {
            IX_LOG_ERROR("Runtime", "Failed to load Forward+ shaders from '%s': %s",
                         shaderDir.string().c_str(), shaderErr.c_str());
            rhiDevice->WaitIdle();
            swapchain.reset();
            rhiDevice.reset();
            window.reset();
            return 1;
        }

        ForwardPlusRendererConfig rendererCfg{};
        rendererCfg.width               = window->GetWidth();
        rendererCfg.height              = window->GetHeight();
        rendererCfg.outputFormat        = swapchain->GetFormat();
        rendererCfg.tierPolicy          = tierPolicy;
        rendererCfg.maxMaterials        = kMaxBindlessMaterials;
        rendererCfg.bloomMipCount       = tierPolicy.enableBloom ? 5U : 0U;
        rendererCfg.enableGpuTimestamps = false;

        sceneRenderer = std::make_unique<ForwardPlusRenderer>();
        if (!sceneRenderer->Initialize(*rhiDevice, rendererCfg, shaders.View())) {
            IX_LOG_ERROR("Runtime", "Failed to initialize ForwardPlusRenderer for scene playback.");
            rhiDevice->WaitIdle();
            sceneRenderer.reset();
            swapchain.reset();
            rhiDevice.reset();
            window.reset();
            return 1;
        }

        ReconstructSceneRenderAssets(*sceneRenderer, scene, sceneMeta, pakArchive.IsOpen() ? &pakArchive : nullptr, tierPolicy);

        frameConfig.debugMode                = ForwardPlusDebugMode::Pbr;
        frameConfig.enableDepthPrepass       = tierPolicy.enableDepthPrepass;
        frameConfig.shadows.enabled          = tierPolicy.enableShadows;
        frameConfig.postProcess.bloomEnabled = tierPolicy.enableBloom;
        frameConfig.enableIbl                = true;
        frameConfig.wireframe                = false;
    }
#endif

    // 5. Engine State & Context (Persistent owner - ADR-013)
    InputState     input{};
    TelemetryQueue telemetryQueue{};

    EngineContext ctx{};
    ctx.scene          = &scene;
    ctx.hardware       = &hw;
    ctx.tierPolicy     = &tierPolicy;
    ctx.platform       = &platformInfo;
    ctx.memoryBudget   = &memoryBudget;
    ctx.frameAllocator = &frameAllocator;
    ctx.input          = &input;
    ctx.telemetryQueue = &telemetryQueue;
    ctx.rhiDevice      = rhiDevice.get();

    // 6. ModuleHost v0
    ModuleHost moduleHost{};
    if (!moduleHost.LoadAndInit(samples::GetSampleModuleDescriptor(), ctx)) {
        IX_LOG_ERROR("Runtime", "Failed to load user module.");
        return 1;
    }

    // 7. Main loop with decoupled fixed_update (60 Hz)
    constexpr f64 kFixedDt      = 1.0 / 60.0;
    f64           accumulator   = 0.0;
    auto          prevTime      = std::chrono::steady_clock::now();
    u64           drainedTelemetry = 0;
    bool          needsResize   = false;
#if defined(IXION_RUNTIME_HAS_RENDERER)
    bool          loggedNoCam   = false;
#endif

    while (window->IsOpen() && !ctx.requestExit) {
        frameAllocator.Reset();
        window->PollEvents(input);

        f64 dt = kFixedDt;
        if (!useHeadless) {
            const auto now = std::chrono::steady_clock::now();
            dt             = std::chrono::duration<f64>(now - prevTime).count();
            prevTime       = now;
            if (dt > 0.1) {
                dt = 0.1;
            }
        }

        accumulator += dt;
        while (accumulator >= kFixedDt) {
            moduleHost.StepFixedUpdate(ctx, kFixedDt);
            accumulator -= kFixedDt;
        }

        moduleHost.StepUpdate(ctx, dt);
        scene.UpdateWorldTransforms();

        // Drain lock-free telemetry queue on the engine side
        TelemetrySample sample{};
        while (telemetryQueue.TryPop(sample)) {
            ++drainedTelemetry;
        }

        // Render frame through agnostic RHI when presenting to a display
        if (swapchain != nullptr && !ctx.requestExit) {
            if (window->ConsumeResizedFlag()) {
                needsResize = true;
            }

            if (window->IsMinimized() || window->GetWidth() == 0 || window->GetHeight() == 0) {
                (void)swapchain->Resize(0, 0);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            } else {
                if (needsResize) {
                    rhiDevice->WaitIdle();
                    const RhiResult r = swapchain->Resize(window->GetWidth(), window->GetHeight());
                    if (r == RhiResult::Success) {
#if defined(IXION_RUNTIME_HAS_RENDERER)
                        if (sceneRenderer != nullptr) {
                            (void)sceneRenderer->OnResize(window->GetWidth(), window->GetHeight());
                        }
#endif
                        needsResize = false;
                    }
                }

                if (!needsResize) {
                    u32 imageIndex = 0;
                    const RhiResult acq = swapchain->AcquireNextImage(imageIndex);
                    if (acq == RhiResult::OutOfDate) {
                        needsResize = true;
                    } else if (acq == RhiResult::Success || acq == RhiResult::Suboptimal) {
                        IRhiCommandList* cmd = rhiDevice->BeginCommandList();
                        if (cmd != nullptr) {
                            bool renderedScene = false;
#if defined(IXION_RUNTIME_HAS_RENDERER)
                            if (sceneRenderer != nullptr && sceneLoadedFromFile) {
                                const f32 aspect = (window->GetHeight() > 0U)
                                                       ? (static_cast<f32>(window->GetWidth()) /
                                                          static_cast<f32>(window->GetHeight()))
                                                       : (16.0f / 9.0f);
                                Camera activeCam{};
                                if (ResolvePrimarySceneCamera(scene, aspect, activeCam)) {
                                    frameConfig.timeSeconds = static_cast<f32>(ctx.totalTimeSeconds);
                                    renderedScene = sceneRenderer->RenderToSwapchain(
                                        *cmd, *swapchain, imageIndex, scene, activeCam, frameConfig);
                                } else {
                                    if (!loggedNoCam) {
                                        IX_LOG_WARN("Runtime", "No Main Camera in Scene");
                                        loggedNoCam = true;
                                    }
                                    RhiRenderPassBeginDesc rp{};
                                    rp.swapchain           = swapchain.get();
                                    rp.swapchainImageIndex = imageIndex;
                                    rp.colorLoadOp         = RhiLoadOp::Clear;
                                    rp.colorStoreOp        = RhiStoreOp::Store;
                                    rp.clearColor          = RhiClearColor{0.0f, 0.0f, 0.0f, 1.0f};
                                    cmd->BeginRenderPass(rp);
                                    cmd->EndRenderPass();
                                    renderedScene = true;
                                }
                            }
#endif
                            if (!renderedScene) {
                                RhiRenderPassBeginDesc rp{};
                                rp.swapchain           = swapchain.get();
                                rp.swapchainImageIndex = imageIndex;
                                rp.colorLoadOp         = RhiLoadOp::Clear;
                                rp.colorStoreOp        = RhiStoreOp::Store;
                                rp.clearColor          = RhiClearColor{0.07f, 0.09f, 0.12f, 1.0f};
                                cmd->BeginRenderPass(rp);
                                cmd->EndRenderPass();
                            }

                            if (cmd->End()) {
                                (void)rhiDevice->SubmitCommandList(cmd, swapchain.get(), imageIndex);
                            }
                        }

                        const RhiResult pres = swapchain->Present(imageIndex);
                        if (pres == RhiResult::OutOfDate || pres == RhiResult::Suboptimal ||
                            acq == RhiResult::Suboptimal) {
                            needsResize = true;
                        }
                    }
                }
            }
        }

        ctx.totalTimeSeconds += dt;
        ++ctx.frameIndex;

        if (runtimeArgs.maxFrames > 0 && ctx.frameIndex >= runtimeArgs.maxFrames) {
            ctx.requestExit = true;
        }
    }

    const MemoryBudgetStats memStats = memoryBudget.GetStats();
    IX_LOG_INFO("Runtime", "Shutting down after %llu frames | entities=%zu | telemetrySamples=%llu | memPeak=%zu bytes",
                static_cast<unsigned long long>(ctx.frameIndex),
                scene.GetEntityCount(),
                static_cast<unsigned long long>(drainedTelemetry),
                memStats.peakBytes);

    // 8. Reverse-order shutdown (GPU idle -> Renderer -> Module -> Swapchain -> Leak Check -> Device -> Window)
    rhiDevice->WaitIdle();
#if defined(IXION_RUNTIME_HAS_RENDERER)
    if (sceneRenderer != nullptr) {
        sceneRenderer->Shutdown();
        sceneRenderer.reset();
    }
#endif
    moduleHost.ShutdownAndUnload(ctx);
    swapchain.reset();

    bool cleanExit = true;
    if (!useHeadless) {
        const RhiResourceStats stats = rhiDevice->GetResourceStats();
        cleanExit = !stats.HasLeaks() && stats.allocatedGpuBytes == 0U;
        std::printf("Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu\n",
                    static_cast<unsigned long long>(ctx.frameIndex),
                    stats.HasLeaks() ? "YES" : "NO",
                    stats.allocatedGpuBytes);
    }

    rhiDevice.reset();
    window.reset();
    pakArchive.Close();

    IX_LOG_INFO("Runtime", "Ixion Runtime exited cleanly.");
    return cleanExit ? 0 : 1;
}
