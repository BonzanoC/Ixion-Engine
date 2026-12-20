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
    #include <cmath>
    #include <fstream>
    #include <unordered_map>
    #include <unordered_set>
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
    bool        headless                 = false;
    bool        offscreen                = false;
#if defined(NDEBUG)
    bool        enableValidation         = false;
#else
    bool        enableValidation         = true;
#endif
    bool        playSession              = false;
    u64         maxFrames                = 0; // 0 = unlimited (or default 3 in --offscreen)
    u32         width                    = 256U;
    u32         height                   = 144U;
    const char* configPath               = nullptr;
    const char* scenePath                = nullptr;
    const char* pakPath                  = nullptr;
    const char* shadersPath              = nullptr;
    const char* outputPpmPath            = nullptr;
    bool        preferMeshShader         = false;
    bool        preferPrimaryVertex      = false;
    bool        preferGpuDriven          = false;
    bool        preferMeshShaderIndirect = false;
    bool        enableHiZ                = false;
    bool        noTwoPhase               = false;
    bool        indirectFallback         = false;
    bool        freezeCull               = false;
    bool        meshletDebug             = false;
    bool        lodDebug                 = false;
    i32         forceLod                 = -1; // -1 = auto, 0..3 = forced LOD
};

RuntimeArgs ParseRuntimeArgs(int argc, char** argv) noexcept {
    RuntimeArgs args{};
    constexpr const char* kMaxFramesPrefix = "--max-frames=";
    constexpr const char* kConfigPrefix    = "--config=";
    constexpr const char* kScenePrefix     = "--scene=";
    constexpr const char* kPakPrefix       = "--pak=";
    constexpr const char* kShadersPrefix   = "--shaders=";
    constexpr const char* kWidthPrefix     = "--width=";
    constexpr const char* kHeightPrefix    = "--height=";
    constexpr const char* kOutputPpmPrefix = "--output-ppm=";
    constexpr const char* kForceLodPrefix  = "--force-lod=";
    const usize maxFramesLen               = std::strlen(kMaxFramesPrefix);
    const usize configLen                  = std::strlen(kConfigPrefix);
    const usize sceneLen                   = std::strlen(kScenePrefix);
    const usize pakLen                     = std::strlen(kPakPrefix);
    const usize shadersLen                 = std::strlen(kShadersPrefix);
    const usize widthLen                   = std::strlen(kWidthPrefix);
    const usize heightLen                  = std::strlen(kHeightPrefix);
    const usize outputPpmLen               = std::strlen(kOutputPpmPrefix);
    const usize forceLodLen                = std::strlen(kForceLodPrefix);

    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        if (std::strcmp(argv[i], "--headless") == 0) {
            args.headless = true;
        } else if (std::strcmp(argv[i], "--offscreen") == 0) {
            args.offscreen = true;
        } else if (std::strcmp(argv[i], "--validation") == 0) {
            args.enableValidation = true;
        } else if (std::strcmp(argv[i], "--no-validation") == 0) {
            args.enableValidation = false;
        } else if (std::strcmp(argv[i], "--play-session") == 0) {
            args.playSession = true;
        } else if (std::strcmp(argv[i], "--mesh-shader") == 0) {
            args.preferMeshShader         = true;
            args.preferPrimaryVertex      = false;
            args.preferGpuDriven          = false;
            args.preferMeshShaderIndirect = false;
        } else if (std::strcmp(argv[i], "--primary-vertex") == 0) {
            args.preferPrimaryVertex      = true;
            args.preferMeshShader         = false;
            args.preferGpuDriven          = false;
            args.preferMeshShaderIndirect = false;
        } else if (std::strcmp(argv[i], "--gpu-driven") == 0) {
            args.preferGpuDriven          = true;
            args.preferMeshShader         = false;
            args.preferPrimaryVertex      = false;
            args.preferMeshShaderIndirect = false;
        } else if (std::strcmp(argv[i], "--mesh-shader-indirect") == 0) {
            args.preferMeshShaderIndirect = true;
            args.preferGpuDriven          = false;
            args.preferMeshShader         = false;
            args.preferPrimaryVertex      = false;
        } else if (std::strcmp(argv[i], "--hiz") == 0) {
            args.enableHiZ = true;
        } else if (std::strcmp(argv[i], "--no-two-phase") == 0) {
            args.noTwoPhase = true;
        } else if (std::strcmp(argv[i], "--indirect-fallback") == 0) {
            args.indirectFallback = true;
        } else if (std::strcmp(argv[i], "--freeze-cull") == 0) {
            args.freezeCull = true;
        } else if (std::strcmp(argv[i], "--meshlet-debug") == 0) {
            args.meshletDebug = true;
            args.lodDebug     = false;
        } else if (std::strcmp(argv[i], "--lod-debug") == 0) {
            args.lodDebug     = true;
            args.meshletDebug = false;
        } else if (std::strncmp(argv[i], kForceLodPrefix, forceLodLen) == 0) {
            char* endPtr = nullptr;
            const long long parsed = std::strtoll(argv[i] + forceLodLen, &endPtr, 10);
            if (endPtr != (argv[i] + forceLodLen) && *endPtr == '\0' && parsed >= 0LL && parsed <= 3LL) {
                args.forceLod = static_cast<i32>(parsed);
            }
        } else if (std::strncmp(argv[i], kMaxFramesPrefix, maxFramesLen) == 0) {
            char* endPtr = nullptr;
            const unsigned long long parsed = std::strtoull(argv[i] + maxFramesLen, &endPtr, 10);
            if (endPtr != (argv[i] + maxFramesLen) && *endPtr == '\0') {
                args.maxFrames = static_cast<u64>(parsed);
            }
        } else if (std::strncmp(argv[i], kWidthPrefix, widthLen) == 0) {
            char* endPtr = nullptr;
            const long long parsed = std::strtoll(argv[i] + widthLen, &endPtr, 10);
            if (endPtr != (argv[i] + widthLen) && *endPtr == '\0' && parsed >= 16LL && parsed <= 8192LL) {
                args.width = static_cast<u32>(parsed);
            }
        } else if (std::strncmp(argv[i], kHeightPrefix, heightLen) == 0) {
            char* endPtr = nullptr;
            const long long parsed = std::strtoll(argv[i] + heightLen, &endPtr, 10);
            if (endPtr != (argv[i] + heightLen) && *endPtr == '\0' && parsed >= 16LL && parsed <= 8192LL) {
                args.height = static_cast<u32>(parsed);
            }
        } else if (std::strncmp(argv[i], kConfigPrefix, configLen) == 0) {
            args.configPath = argv[i] + configLen;
        } else if (std::strncmp(argv[i], kScenePrefix, sceneLen) == 0) {
            args.scenePath = argv[i] + sceneLen;
        } else if (std::strncmp(argv[i], kPakPrefix, pakLen) == 0) {
            args.pakPath = argv[i] + pakLen;
        } else if (std::strncmp(argv[i], kShadersPrefix, shadersLen) == 0) {
            args.shadersPath = argv[i] + shadersLen;
        } else if (std::strncmp(argv[i], kOutputPpmPrefix, outputPpmLen) == 0) {
            args.outputPpmPath = argv[i] + outputPpmLen;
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
                                  const TierPolicy& tierPolicy,
                                  GltfUploadResult* outPakResult = nullptr,
                                  u32* outTotalMipSkips = nullptr) noexcept {
    if (outPakResult != nullptr) {
        *outPakResult = {};
    }
    if (outTotalMipSkips != nullptr) {
        *outTotalMipSkips = 0U;
    }
    const MeshData primSphere = CreateUvSphereMesh(24U, 48U, 0.5f);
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
        if (outPakResult != nullptr) {
            *outPakResult = pakRes;
        }
        if (outTotalMipSkips != nullptr) {
            *outTotalMipSkips = totalMipSkips;
        }
        IX_LOG_INFO("Runtime",
                    "Loaded baked .pak: meshes=%u (v2=%u, lods=%u, meshlets=%u), materials=%u, textures=%u | success=%s | mipSkips=%u",
                    pakRes.uploadedMeshes,
                    pakRes.uploadedMeshV2Count,
                    pakRes.uploadedLodCount,
                    pakRes.uploadedMeshletCount,
                    pakRes.uploadedMaterials,
                    pakRes.uploadedTextures,
                    pakRes.success ? "YES" : "NO",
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

std::filesystem::path ResolveRuntimeShaderDir(const std::filesystem::path& exeDir,
                                              const char* explicitShaderDir = nullptr) noexcept {
    if (explicitShaderDir != nullptr && explicitShaderDir[0] != '\0') {
        return std::filesystem::path(explicitShaderDir);
    }
    if (!exeDir.empty()) {
        std::error_code ec{};
        const std::filesystem::path localShaders = exeDir / "shaders";
        if (std::filesystem::is_directory(localShaders, ec)) {
            return localShaders;
        }
    }
    return std::filesystem::path(IXION_RENDER_SHADER_DIR);
}

bool WriteRgba8ToPpmP6(const std::filesystem::path& path,
                       u32 width,
                       u32 height,
                       const std::vector<u8>& rgbaPixels) noexcept {
    try {
        if (path.empty() || width == 0U || height == 0U ||
            rgbaPixels.size() < static_cast<usize>(width) * static_cast<usize>(height) * 4U) {
            return false;
        }
        if (path.has_parent_path()) {
            std::error_code ec{};
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        const std::string header = "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
        ofs.write(header.data(), static_cast<std::streamsize>(header.size()));

        const usize pixelCount = static_cast<usize>(width) * static_cast<usize>(height);
        std::vector<u8> rgb(pixelCount * 3U);
        for (usize i = 0U; i < pixelCount; ++i) {
            rgb[i * 3U + 0U] = rgbaPixels[i * 4U + 0U];
            rgb[i * 3U + 1U] = rgbaPixels[i * 4U + 1U];
            rgb[i * 3U + 2U] = rgbaPixels[i * 4U + 2U];
        }
        ofs.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
        return ofs.good();
    } catch (...) {
        return false;
    }
}

int RunOffscreenVulkanMode(const RuntimeArgs& runtimeArgs,
                           const std::filesystem::path& exeDir,
                           HardwareCapabilities& hw,
                           const TierConfigOverride& tierOverride,
                           PakArchive& pakArchive,
                           Scene& scene,
                           const SceneSerializationMetadata& sceneMeta,
                           bool sceneLoadedFromFile) noexcept {
    if (!sceneLoadedFromFile) {
        IX_LOG_ERROR("Runtime", "--offscreen requires a scene via --pak= (with scene/main.ixscene) or --scene=.");
        return 1;
    }

    RhiDeviceDesc rhiDesc{};
    rhiDesc.preferredBackend  = RhiBackend::Vulkan;
    rhiDesc.appName           = "Ixion Engine Runtime [Offscreen]";
    rhiDesc.enableValidation  = runtimeArgs.enableValidation;
    rhiDesc.preferDiscreteGpu = true;

    auto rhiDevice = CreateRhiDevice(rhiDesc);
    if (!rhiDevice || rhiDevice->GetBackend() != RhiBackend::Vulkan) {
        IX_LOG_ERROR("Runtime", "Failed to initialize Vulkan RHI device in --offscreen mode.");
        return 1;
    }

    hw.gpu = rhiDevice->GetGpuCapabilities();
    const TierPolicy tierPolicy = ResolveTierPolicy(hw, tierOverride);
    LogCapabilitiesSummary(hw, tierPolicy);

    const std::filesystem::path shaderDir = ResolveRuntimeShaderDir(exeDir, runtimeArgs.shadersPath);
    ForwardPlusShaderStorage    shaders{};
    std::string                 shaderErr{};
    if (!LoadForwardPlusShadersFromDirectory(shaderDir, shaders, &shaderErr)) {
        IX_LOG_ERROR("Runtime", "Offscreen failed to load Forward+ shaders from '%s': %s",
                     shaderDir.string().c_str(), shaderErr.c_str());
        rhiDevice->WaitIdle();
        rhiDevice.reset();
        return 1;
    }

    const u32 width      = runtimeArgs.width;
    const u32 height     = runtimeArgs.height;
    const u64 frameCount = (runtimeArgs.maxFrames > 0U) ? runtimeArgs.maxFrames : 3ULL;

    ForwardPlusRendererConfig rendererCfg{};
    rendererCfg.width               = width;
    rendererCfg.height              = height;
    rendererCfg.outputFormat        = RhiFormat::RGBA8_SRGB;
    rendererCfg.tierPolicy          = tierPolicy;
    rendererCfg.maxMaterials        = kMaxBindlessMaterials;
    rendererCfg.bloomMipCount       = tierPolicy.enableBloom ? 5U : 0U;
    rendererCfg.enableGpuTimestamps = true;

    auto renderer = std::make_unique<ForwardPlusRenderer>();
    if (!renderer->Initialize(*rhiDevice, rendererCfg, shaders.View())) {
        IX_LOG_ERROR("Runtime", "Offscreen failed to initialize ForwardPlusRenderer.");
        rhiDevice->WaitIdle();
        renderer.reset();
        rhiDevice.reset();
        return 1;
    }

    GltfUploadResult pakUploadRes{};
    u32              totalMipSkips = 0U;
    ReconstructSceneRenderAssets(*renderer,
                                 scene,
                                 sceneMeta,
                                 pakArchive.IsOpen() ? &pakArchive : nullptr,
                                 tierPolicy,
                                 &pakUploadRes,
                                 &totalMipSkips);

    ForwardPlusFrameConfig frameConfig{};
    frameConfig.debugMode = ForwardPlusDebugMode::Pbr;
    if (runtimeArgs.meshletDebug) {
        frameConfig.debugMode = ForwardPlusDebugMode::MeshletId;
    } else if (runtimeArgs.lodDebug) {
        frameConfig.debugMode = ForwardPlusDebugMode::LodLevel;
    }
    if (runtimeArgs.preferMeshShaderIndirect) {
        frameConfig.geometryPath = GeometryPipelinePath::OpportunisticMeshShaderIndirect;
    } else if (runtimeArgs.preferGpuDriven) {
        frameConfig.geometryPath = GeometryPipelinePath::PrimaryVertexGpuDriven;
    } else if (runtimeArgs.preferMeshShader) {
        frameConfig.geometryPath = GeometryPipelinePath::OpportunisticMeshShader;
    } else if (runtimeArgs.preferPrimaryVertex) {
        frameConfig.geometryPath = GeometryPipelinePath::PrimaryVertex;
    } else {
        frameConfig.geometryPath = GeometryPipelinePath::Auto;
    }
    frameConfig.forcedLod                = runtimeArgs.forceLod;
    frameConfig.enableDepthPrepass       = tierPolicy.enableDepthPrepass;
    frameConfig.shadows.enabled          = tierPolicy.enableShadows;
    frameConfig.postProcess.bloomEnabled = tierPolicy.enableBloom;
    frameConfig.enableIbl                = true;
    frameConfig.wireframe                = false;
    frameConfig.enableHiZCulling         = runtimeArgs.enableHiZ && renderer->SupportsHiZCulling();
    frameConfig.enableTwoPhaseHiZ        = !runtimeArgs.noTwoPhase;
    frameConfig.forceIndirectFallback    = runtimeArgs.indirectFallback;
    frameConfig.freezeCullingCamera      = runtimeArgs.freezeCull;

    const RhiTextureDesc targetDesc{
        width,
        height,
        1U,
        RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "RuntimeOffscreenTarget"
    };
    const RhiTextureHandle targetTex = rhiDevice->CreateTexture(targetDesc);
    if (!targetTex.IsValid()) {
        IX_LOG_ERROR("Runtime", "Offscreen failed to create RGBA8_SRGB render target (%ux%u).", width, height);
        rhiDevice->WaitIdle();
        renderer->Shutdown();
        renderer.reset();
        rhiDevice.reset();
        return 1;
    }

    scene.UpdateWorldTransforms();
    const f32 aspect = (height > 0U) ? (static_cast<f32>(width) / static_cast<f32>(height)) : (16.0f / 9.0f);
    Camera activeCam{};
    if (!ResolvePrimarySceneCamera(scene, aspect, activeCam)) {
        IX_LOG_ERROR("Runtime", "Offscreen scene has no primary CameraComponent.");
        rhiDevice->WaitIdle();
        rhiDevice->DestroyTexture(targetTex);
        renderer->Shutdown();
        renderer.reset();
        rhiDevice.reset();
        return 1;
    }

    bool renderOk = true;
    for (u64 f = 0ULL; f < frameCount; ++f) {
        frameConfig.timeSeconds = static_cast<f32>(f) / 60.0f;
        IRhiCommandList* cmd    = rhiDevice->BeginCommandList();
        if (cmd == nullptr) {
            renderOk = false;
            break;
        }
        const RhiTextureLayout initialLayout = (f == 0ULL) ? RhiTextureLayout::Undefined : RhiTextureLayout::TransferSrc;
        if (!renderer->RenderToTexture(*cmd,
                                       static_cast<u32>(f),
                                       targetTex,
                                       targetDesc,
                                       initialLayout,
                                       RhiTextureLayout::TransferSrc,
                                       scene,
                                       activeCam,
                                       frameConfig)) {
            renderOk = false;
            break;
        }
        if (!cmd->End() || !rhiDevice->SubmitCommandList(cmd, nullptr, 0U)) {
            renderOk = false;
            break;
        }
    }

    rhiDevice->WaitIdle();

    ForwardPlusFrameMetrics lastMetrics{};
    if (renderOk && frameCount > 0ULL) {
        (void)renderer->CollectFrameMetrics(static_cast<u32>(frameCount - 1ULL), lastMetrics);
    }

    std::vector<u8> pixels(static_cast<usize>(width) * static_cast<usize>(height) * 4U, 0U);
    const bool readbackOk = renderOk && rhiDevice->ReadbackTextureData(
                                            targetTex, pixels.data(), pixels.size(), RhiTextureLayout::TransferSrc);

    usize nonZeroPixels  = 0U;
    usize nonBgPixels    = 0U;
    usize distinctColors = 0U;
    u64   sumR           = 0ULL;
    u64   sumG           = 0ULL;
    u64   sumB           = 0ULL;
    bool  ppmOk          = true;

    if (readbackOk && pixels.size() >= 4U) {
        const i32 bgR = static_cast<i32>(pixels[0]);
        const i32 bgG = static_cast<i32>(pixels[1]);
        const i32 bgB = static_cast<i32>(pixels[2]);
        const usize pixelCount = static_cast<usize>(width) * static_cast<usize>(height);
        std::unordered_set<u32> uniqueRgb{};
        uniqueRgb.reserve(4096U);

        for (usize i = 0U; i < pixelCount; ++i) {
            const u8 r = pixels[i * 4U + 0U];
            const u8 g = pixels[i * 4U + 1U];
            const u8 b = pixels[i * 4U + 2U];
            sumR += r;
            sumG += g;
            sumB += b;
            if ((r | g | b) != 0U) {
                ++nonZeroPixels;
            }
            const i32 diff = std::abs(static_cast<i32>(r) - bgR) +
                             std::abs(static_cast<i32>(g) - bgG) +
                             std::abs(static_cast<i32>(b) - bgB);
            if (diff > 6) {
                ++nonBgPixels;
            }
            uniqueRgb.insert((static_cast<u32>(r) << 16U) | (static_cast<u32>(g) << 8U) | static_cast<u32>(b));
        }
        distinctColors = uniqueRgb.size();

        const f64 invPixels = 1.0 / static_cast<f64>(pixelCount);
        IX_LOG_INFO("Runtime",
                    "Offscreen readback stats | nonZero=%zu/%zu | nonBg=%zu | distinctColors=%zu | avgRGB=(%.1f, %.1f, %.1f)",
                    nonZeroPixels,
                    pixelCount,
                    nonBgPixels,
                    distinctColors,
                    static_cast<f64>(sumR) * invPixels,
                    static_cast<f64>(sumG) * invPixels,
                    static_cast<f64>(sumB) * invPixels);

        if (runtimeArgs.outputPpmPath != nullptr && runtimeArgs.outputPpmPath[0] != '\0') {
            ppmOk = WriteRgba8ToPpmP6(runtimeArgs.outputPpmPath, width, height, pixels);
            if (ppmOk) {
                IX_LOG_INFO("Runtime", "Wrote offscreen PPM frame to '%s'.", runtimeArgs.outputPpmPath);
            } else {
                IX_LOG_ERROR("Runtime", "Failed to write offscreen PPM frame to '%s'.", runtimeArgs.outputPpmPath);
            }
        }
    }

    rhiDevice->DestroyTexture(targetTex);
    renderer->Shutdown();
    renderer.reset();

    const RhiResourceStats stats = rhiDevice->GetResourceStats();
    const bool noLeaks = !stats.HasLeaks() && stats.allocatedGpuBytes == 0U;
    const bool pass    = renderOk && readbackOk && (nonBgPixels > 0U) && (distinctColors >= 4U) && ppmOk && noLeaks;

    const char* geoPathStr = "PrimaryVertex";
    if (lastMetrics.indirectMeshShaderPathActive) {
        geoPathStr = "MeshShaderIndirect";
    } else if (lastMetrics.gpuDrivenPathActive) {
        geoPathStr = "PrimaryVertexGpuDriven";
    } else if (lastMetrics.meshShaderPathActive) {
        geoPathStr = "MeshShader";
    }

    std::printf("Offscreen Vulkan complete: frames=%llu | size=%ux%u | v2=%u | lods=%u | meshlets=%u | mipSkips=%u | geoPath=%s | readback=%s (nonBg=%zu, distinct=%zu) | liveLeaks=%s | gpuBytes=%zu | hiz=%s\n",
                static_cast<unsigned long long>(frameCount),
                width,
                height,
                pakUploadRes.uploadedMeshV2Count,
                pakUploadRes.uploadedLodCount,
                pakUploadRes.uploadedMeshletCount,
                totalMipSkips,
                geoPathStr,
                (readbackOk && nonBgPixels > 0U && distinctColors >= 4U) ? "OK" : "FAIL",
                nonBgPixels,
                distinctColors,
                stats.HasLeaks() ? "YES" : "NO",
                stats.allocatedGpuBytes,
                lastMetrics.hiZCullingActive ? "ON" : "OFF");

    rhiDevice.reset();
    pakArchive.Close();
    return pass ? 0 : 1;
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
        if (useHeadless && !runtimeArgs.offscreen) {
            u32 meshV2Count  = 0U;
            u32 meshletTotal = 0U;
            for (u32 i = 0U; i < pakArchive.GetEntryCount(); ++i) {
                PakEntryView entry{};
                if (!pakArchive.GetEntry(i, entry) || entry.assetType != IxPakAssetType::Mesh) {
                    continue;
                }
                BakedMeshView meshView{};
                if (pakArchive.ReadMeshView(entry.logicalPath, meshView) && meshView.HasMeshletsAndLods()) {
                    ++meshV2Count;
                    meshletTotal += static_cast<u32>(meshView.meshlets.size());
                }
            }
            IX_LOG_INFO("Runtime", "Headless .pak inspect | pakEntries=%u | meshV2=%u | meshlets=%u",
                        pakArchive.GetEntryCount(),
                        meshV2Count,
                        meshletTotal);
        }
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

    if (runtimeArgs.offscreen) {
#if defined(IXION_RUNTIME_HAS_RENDERER)
        return RunOffscreenVulkanMode(runtimeArgs,
                                      exeDir,
                                      hw,
                                      tierOverride,
                                      pakArchive,
                                      scene,
                                      sceneMeta,
                                      sceneLoadedFromFile);
#else
        IX_LOG_ERROR("Runtime", "--offscreen requires a Vulkan/Render-enabled build (IXION_ENABLE_VULKAN_HEADLESS=ON).");
        pakArchive.Close();
        return 1;
#endif
    }

    // 2. RHI Device (Null in headless/ARM64 Level-1; Vulkan on desktop display)
    RhiDeviceDesc rhiDesc{};
    rhiDesc.preferredBackend  = useHeadless ? RhiBackend::Null : RhiBackend::Vulkan;
    rhiDesc.appName           = runtimeArgs.playSession ? "Ixion Runtime [Play]" : "Ixion Engine Runtime";
    rhiDesc.enableValidation  = runtimeArgs.enableValidation;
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
        const std::filesystem::path shaderDir = ResolveRuntimeShaderDir(exeDir, runtimeArgs.shadersPath);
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
        if (runtimeArgs.meshletDebug) {
            frameConfig.debugMode = ForwardPlusDebugMode::MeshletId;
        } else if (runtimeArgs.lodDebug) {
            frameConfig.debugMode = ForwardPlusDebugMode::LodLevel;
        }
        if (runtimeArgs.preferMeshShaderIndirect) {
            frameConfig.geometryPath = GeometryPipelinePath::OpportunisticMeshShaderIndirect;
        } else if (runtimeArgs.preferGpuDriven) {
            frameConfig.geometryPath = GeometryPipelinePath::PrimaryVertexGpuDriven;
        } else if (runtimeArgs.preferMeshShader) {
            frameConfig.geometryPath = GeometryPipelinePath::OpportunisticMeshShader;
        } else if (runtimeArgs.preferPrimaryVertex) {
            frameConfig.geometryPath = GeometryPipelinePath::PrimaryVertex;
        } else {
            frameConfig.geometryPath = GeometryPipelinePath::Auto;
        }
        frameConfig.forcedLod                = runtimeArgs.forceLod;
        frameConfig.enableDepthPrepass       = tierPolicy.enableDepthPrepass;
        frameConfig.shadows.enabled          = tierPolicy.enableShadows;
        frameConfig.postProcess.bloomEnabled = tierPolicy.enableBloom;
        frameConfig.enableIbl                = true;
        frameConfig.wireframe                = false;
        frameConfig.enableHiZCulling         = runtimeArgs.enableHiZ && sceneRenderer->SupportsHiZCulling();
        frameConfig.enableTwoPhaseHiZ        = !runtimeArgs.noTwoPhase;
        frameConfig.forceIndirectFallback    = runtimeArgs.indirectFallback;
        frameConfig.freezeCullingCamera      = runtimeArgs.freezeCull;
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
    bool          loggedNoCam            = false;
    bool          renderedAnySceneFrame  = false;
    u32           lastRenderedImageIndex = 0U;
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
                                    if (renderedScene) {
                                        renderedAnySceneFrame  = true;
                                        lastRenderedImageIndex = imageIndex;
                                    }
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
    bool                    hasRendererMetrics = false;
    ForwardPlusFrameMetrics lastFrameMetrics{};
    if (sceneRenderer != nullptr) {
        if (renderedAnySceneFrame) {
            hasRendererMetrics = sceneRenderer->CollectFrameMetrics(lastRenderedImageIndex, lastFrameMetrics);
        }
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
#if defined(IXION_RUNTIME_HAS_RENDERER)
        if (hasRendererMetrics) {
            const char* winGeoPathStr = "PrimaryVertex";
            if (lastFrameMetrics.indirectMeshShaderPathActive) {
                winGeoPathStr = "MeshShaderIndirect";
            } else if (lastFrameMetrics.gpuDrivenPathActive) {
                winGeoPathStr = "PrimaryVertexGpuDriven";
            } else if (lastFrameMetrics.meshShaderPathActive) {
                winGeoPathStr = "MeshShader";
            }
            std::printf("Closed cleanly after %llu frames | geoPath=%s | lods=[%u/%u/%u/%u] | liveLeaks=%s | gpuBytes=%zu\n",
                        static_cast<unsigned long long>(ctx.frameIndex),
                        winGeoPathStr,
                        lastFrameMetrics.lodEntityCounts[0],
                        lastFrameMetrics.lodEntityCounts[1],
                        lastFrameMetrics.lodEntityCounts[2],
                        lastFrameMetrics.lodEntityCounts[3],
                        stats.HasLeaks() ? "YES" : "NO",
                        stats.allocatedGpuBytes);
        } else
#endif
        {
            std::printf("Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu\n",
                        static_cast<unsigned long long>(ctx.frameIndex),
                        stats.HasLeaks() ? "YES" : "NO",
                        stats.allocatedGpuBytes);
        }
    }

    rhiDevice.reset();
    window.reset();
    pakArchive.Close();

    IX_LOG_INFO("Runtime", "Ixion Runtime exited cleanly.");
    return cleanExit ? 0 : 1;
}
