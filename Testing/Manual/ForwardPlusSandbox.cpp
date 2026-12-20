#include <ixion/core/Capabilities.h>
#include <ixion/core/Log.h>
#include <ixion/core/MathUtils.h>
#include <ixion/engine/AssetLoader.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshComponent.h>
#include <ixion/engine/MeshData.h>
#include <ixion/engine/Scene.h>
#include <ixion/platform/Input.h>
#include <ixion/platform/Window.h>
#include <ixion/render/ForwardPlusRenderer.h>
#include <ixion/render/IndustrialStressScene.h>
#include <ixion/rhi/IRhiDevice.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace ixion;

namespace {

enum class ViewPreset : u32 {
    PbrIbl         = 0U,
    DebugLambert   = 1U,
    ClusterHeatmap = 2U,
    CsmCascades    = 3U,
    MeshletId      = 4U,
    LodLevel       = 5U
};

const char* ViewPresetName(ViewPreset preset) noexcept {
    switch (preset) {
        case ViewPreset::PbrIbl:         return "PBR+IBL";
        case ViewPreset::DebugLambert:   return "DebugLambert";
        case ViewPreset::ClusterHeatmap: return "ClusterHeatmap";
        case ViewPreset::CsmCascades:    return "CsmCascades";
        case ViewPreset::MeshletId:      return "MeshletId";
        case ViewPreset::LodLevel:       return "LodLevel";
    }
    return "Unknown";
}

struct SandboxOptions {
    std::string          scenePath{};
    std::string          hdrPath{};
    u32                  demoLights       = 24U;
    ViewPreset           initialView      = ViewPreset::PbrIbl;
    bool                 stressScene      = false;
    u32                  stressGrid       = 32U;
    bool                 noShadows        = false;
    bool                 noBloom          = false;
    bool                 noIbl            = false;
    bool                 forceTbdr        = false;
    bool                 startFreeFly     = false;
    i32                  forcedLod        = -1;
    bool                 noMeshletCull    = false;
    f32                  lodMaxPixelError = 1.5f;
    GeometryPipelinePath geometryPath     = GeometryPipelinePath::Auto;
    bool                 enableHiZ        = false;
    bool                 noTwoPhase       = false;
    bool                 indirectFallback = false;
    bool                 freezeCull       = false;
#if defined(NDEBUG)
    bool                 enableValidation = false;
#else
    bool                 enableValidation = true;
#endif
    u64                  maxFrames        = 0ULL; // 0 == unlimited
    u64                  metricsInterval  = 120ULL;
};

struct AnimatedLightRecord {
    Entity entity      = kNullEntity;
    f32    baseAngle   = 0.0f;
    f32    orbitRadius = 4.0f;
    f32    baseHeight  = 2.0f;
    f32    speed       = 0.5f;
    f32    bobAmp      = 0.5f;
};

SandboxOptions ParseSandboxArgs(int argc, char** argv) noexcept {
    SandboxOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strncmp(arg, "--scene=", 8) == 0) {
            opts.scenePath = arg + 8;
        } else if (std::strncmp(arg, "--hdr=", 6) == 0) {
            opts.hdrPath = arg + 6;
        } else if (std::strncmp(arg, "--demo-lights=", 14) == 0) {
            const long long val = std::strtoll(arg + 14, nullptr, 10);
            opts.demoLights = static_cast<u32>(std::clamp(val, 0LL, 256LL));
        } else if (std::strcmp(arg, "--lambert") == 0) {
            opts.initialView = ViewPreset::DebugLambert;
        } else if (std::strcmp(arg, "--heatmap") == 0) {
            opts.initialView = ViewPreset::ClusterHeatmap;
        } else if (std::strcmp(arg, "--debug-cascades") == 0) {
            opts.initialView = ViewPreset::CsmCascades;
        } else if (std::strcmp(arg, "--meshlet-debug") == 0) {
            opts.initialView = ViewPreset::MeshletId;
        } else if (std::strcmp(arg, "--lod-debug") == 0) {
            opts.initialView = ViewPreset::LodLevel;
        } else if (std::strncmp(arg, "--force-lod=", 12) == 0) {
            const long long val = std::strtoll(arg + 12, nullptr, 10);
            opts.forcedLod      = static_cast<i32>(std::clamp(val, 0LL, 3LL));
        } else if (std::strcmp(arg, "--no-meshlet-cull") == 0) {
            opts.noMeshletCull = true;
        } else if (std::strcmp(arg, "--stress-scene") == 0) {
            opts.stressScene = true;
        } else if (std::strncmp(arg, "--stress-grid=", 14) == 0) {
            const long long val = std::strtoll(arg + 14, nullptr, 10);
            opts.stressGrid  = static_cast<u32>(std::clamp(val, 2LL, 64LL));
            opts.stressScene = true;
        } else if (std::strcmp(arg, "--gpu-driven") == 0) {
            opts.geometryPath = GeometryPipelinePath::PrimaryVertexGpuDriven;
        } else if (std::strcmp(arg, "--mesh-shader-indirect") == 0) {
            opts.geometryPath = GeometryPipelinePath::OpportunisticMeshShaderIndirect;
        } else if (std::strcmp(arg, "--mesh-shader") == 0) {
            opts.geometryPath = GeometryPipelinePath::OpportunisticMeshShader;
        } else if (std::strcmp(arg, "--primary-vertex") == 0) {
            opts.geometryPath = GeometryPipelinePath::PrimaryVertex;
        } else if (std::strcmp(arg, "--hiz") == 0) {
            opts.enableHiZ = true;
        } else if (std::strcmp(arg, "--no-two-phase") == 0) {
            opts.noTwoPhase = true;
        } else if (std::strcmp(arg, "--indirect-fallback") == 0) {
            opts.indirectFallback = true;
        } else if (std::strcmp(arg, "--freeze-cull") == 0) {
            opts.freezeCull = true;
        } else if (std::strcmp(arg, "--validation") == 0) {
            opts.enableValidation = true;
        } else if (std::strcmp(arg, "--no-validation") == 0) {
            opts.enableValidation = false;
        } else if (std::strncmp(arg, "--lod-error=", 12) == 0) {
            const f32 val = std::strtof(arg + 12, nullptr);
            if (std::isfinite(val) && val > 0.0f) {
                opts.lodMaxPixelError = std::clamp(val, 0.05f, 32.0f);
            }
        } else if (std::strcmp(arg, "--no-shadows") == 0) {
            opts.noShadows = true;
        } else if (std::strcmp(arg, "--no-bloom") == 0) {
            opts.noBloom = true;
        } else if (std::strcmp(arg, "--no-ibl") == 0) {
            opts.noIbl = true;
        } else if (std::strcmp(arg, "--tbdr") == 0) {
            opts.forceTbdr = true;
        } else if (std::strcmp(arg, "--freefly") == 0) {
            opts.startFreeFly = true;
        } else if (std::strncmp(arg, "--max-frames=", 13) == 0) {
            const long long val = std::strtoll(arg + 13, nullptr, 10);
            if (val > 0LL) {
                opts.maxFrames = static_cast<u64>(val);
            }
        } else if (std::strncmp(arg, "--metrics-interval=", 19) == 0) {
            const long long val = std::strtoll(arg + 19, nullptr, 10);
            if (val > 0LL) {
                opts.metricsInterval = static_cast<u64>(val);
            }
        }
    }
    return opts;
}

Quat MakeRotationFromForward(const Vec3& desiredForward) noexcept {
    const f32 len = glm::length(desiredForward);
    if (len <= kEpsilon) {
        return Quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    const Vec3 fwd = desiredForward / len;
    const Vec3 upRef = (std::fabs(fwd.y) < 0.99f) ? kWorldUp : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 right = glm::normalize(glm::cross(fwd, upRef));
    const Vec3 up    = glm::cross(right, fwd);
    // In right-handed basis, local -Z is forward -> +Z axis is -fwd
    Mat3 basis(1.0f);
    basis[0] = right;
    basis[1] = up;
    basis[2] = -fwd;
    return glm::normalize(glm::quat_cast(basis));
}

void ApplyViewPreset(ViewPreset preset, ForwardPlusFrameConfig& cfg) noexcept {
    cfg.shadows.debugCascades = false;
    switch (preset) {
        case ViewPreset::PbrIbl:
            cfg.debugMode = ForwardPlusDebugMode::Pbr;
            break;
        case ViewPreset::DebugLambert:
            cfg.debugMode = ForwardPlusDebugMode::DebugLambert;
            break;
        case ViewPreset::ClusterHeatmap:
            cfg.debugMode = ForwardPlusDebugMode::ClusterHeatmap;
            break;
        case ViewPreset::CsmCascades:
            cfg.debugMode             = ForwardPlusDebugMode::CsmCascades;
            cfg.shadows.debugCascades = true;
            break;
        case ViewPreset::MeshletId:
            cfg.debugMode = ForwardPlusDebugMode::MeshletId;
            break;
        case ViewPreset::LodLevel:
            cfg.debugMode = ForwardPlusDebugMode::LodLevel;
            break;
    }
}

void LogTelemetry(u64 frameCount,
                  f64 fps,
                  f64 avgCpuMs,
                  const ForwardPlusFrameMetrics& m,
                  const ForwardPlusFrameConfig& cfg,
                  ViewPreset preset) {
    const char* activeGeoPath = "PrimaryVertex";
    if (m.indirectMeshShaderPathActive) {
        activeGeoPath = "MeshShaderIndirect";
    } else if (m.gpuDrivenPathActive) {
        activeGeoPath = "PrimaryVertexGpuDriven";
    } else if (m.meshShaderPathActive) {
        activeGeoPath = "MeshShader";
    }
    const char* hiZLabel = m.hiZCullingActive
                               ? (m.hiZTwoPhaseActive ? "ON(2P)" : "ON(1P)")
                               : "OFF";

    IX_LOG_INFO("ForwardPlusSandbox",
                "Frame %llu | %.1f FPS | CPU %.2f ms | GPU %.3f ms | geoPath=%s | meshes=%u culled=%u shadows=%u lights=%u | indirectDraws=%u indirectMeshDispatches=%u | hiZ=%s frozen=%s | passes=%u/%u | view=%s zpre=%s csm=%s bloom=%s ibl=%s",
                static_cast<unsigned long long>(frameCount),
                fps,
                avgCpuMs,
                m.totalGpuTimeMs,
                activeGeoPath,
                m.submittedMeshes,
                m.culledMeshes,
                m.shadowCasters,
                m.activeLocalLights,
                m.submittedIndirectDraws,
                m.submittedIndirectMeshTaskDispatches,
                hiZLabel,
                m.cullingCameraFrozen ? "YES" : "NO",
                m.executedGraphPasses,
                m.culledGraphPasses,
                ViewPresetName(preset),
                cfg.enableDepthPrepass ? "ON" : "OFF",
                cfg.shadows.enabled ? "ON" : "OFF",
                cfg.postProcess.bloomEnabled ? "ON" : "OFF",
                cfg.enableIbl ? "ON" : "OFF");

    if (m.gpuDrivenPathActive) {
        const GpuCullStats& gs = m.gpuCullStats;
        IX_LOG_INFO("ForwardPlusSandbox",
                    "GPU-Driven Stats: instVis=%u instCulled=%u | meshlets=%u/%u (frustum=%u cone=%u hiZ=%u disocc=%u ovf=%u) | buckets=[single=%u double=%u] | gpuLods=[%u/%u/%u/%u]",
                    gs.visibleInstanceCount,
                    gs.frustumCulledInstanceCount,
                    gs.visibleMeshletCount,
                    gs.totalCandidateMeshlets,
                    gs.frustumCulledMeshletCount,
                    gs.coneCulledMeshletCount,
                    gs.hiZCulledMeshletCount,
                    gs.hiZDisoccludedMeshletCount,
                    gs.overflowedDrawCount,
                    gs.singleSidedDrawCount,
                    gs.doubleSidedDrawCount,
                    gs.lodInstanceCounts[0],
                    gs.lodInstanceCounts[1],
                    gs.lodInstanceCounts[2],
                    gs.lodInstanceCounts[3]);
    } else {
        IX_LOG_INFO("ForwardPlusSandbox",
                    "CPU/Mesh Stats: meshlets=%u/%u (culled=%u draws=%u taskDispatches=%u) | lods=[%u/%u/%u/%u]",
                    m.visibleMeshlets,
                    m.totalMeshlets,
                    m.culledMeshlets,
                    m.submittedMeshletDraws,
                    m.submittedMeshTaskDispatches,
                    m.lodEntityCounts[0],
                    m.lodEntityCounts[1],
                    m.lodEntityCounts[2],
                    m.lodEntityCounts[3]);
    }

    if (!m.passTimings.empty()) {
        std::string breakdown;
        breakdown.reserve(m.passTimings.size() * 28U);
        char buf[64]{};
        for (usize i = 0U; i < m.passTimings.size(); ++i) {
            const RgPassTiming& t = m.passTimings[i];
            std::snprintf(buf, sizeof(buf), "%s%s=%.3fms",
                          (i > 0U) ? " | " : "",
                          t.passName ? t.passName : "pass",
                          t.gpuTimeMs);
            breakdown += buf;
        }
        IX_LOG_INFO("ForwardPlusSandbox", "GPU Passes: %s", breakdown.c_str());
    }
}

void AddAnimatedPointLights(Scene& scene,
                            const Vec3& center,
                            f32 sceneRadius,
                            u32 count,
                            std::vector<AnimatedLightRecord>& outLights) {
    outLights.clear();
    outLights.reserve(count);
    auto& reg = scene.GetRegistry();

    const std::array<Vec3, 6> palette{{
        Vec3{1.0f, 0.35f, 0.15f},
        Vec3{0.20f, 0.70f, 1.0f},
        Vec3{0.30f, 1.0f, 0.45f},
        Vec3{1.0f, 0.25f, 0.80f},
        Vec3{1.0f, 0.85f, 0.25f},
        Vec3{0.45f, 0.35f, 1.0f}
    }};

    const f32 baseR      = std::max(sceneRadius * 0.55f, 2.2f);
    const f32 lightRange = std::clamp(sceneRadius * 0.85f, 3.5f, 22.0f);
    const f32 intensity  = std::clamp(sceneRadius * 0.75f, 3.0f, 14.0f);

    for (u32 i = 0U; i < count; ++i) {
        const std::string name = "DemoPointLight_" + std::to_string(i);
        const Entity      ent  = scene.CreateEntity(name.c_str());

        const f32 ring      = static_cast<f32>(i % 3U);
        const f32 angle     = (2.0f * kPi * static_cast<f32>(i)) / static_cast<f32>(std::max(count, 1U));
        const f32 orbitR    = baseR * (0.45f + 0.32f * ring);
        const f32 baseH     = center.y + std::max(sceneRadius * 0.12f, 0.5f) * (1.0f + ring * 0.75f);
        const f32 speed     = ((i % 2U) == 0U ? 1.0f : -1.0f) * (0.35f + 0.12f * ring);
        const f32 bobAmp    = std::max(sceneRadius * 0.08f, 0.35f);

        auto& tf          = reg.get<TransformComponent>(ent);
        tf.local.position = Vec3{
            center.x + std::cos(angle) * orbitR,
            baseH,
            center.z + std::sin(angle) * orbitR
        };
        scene.MarkTransformDirty(ent);

        LightComponent lc{};
        lc.type      = LightType::Point;
        lc.color     = palette[i % palette.size()];
        lc.intensity = intensity;
        lc.range     = lightRange;
        lc.enabled   = true;
        reg.emplace<LightComponent>(ent, lc);

        outLights.push_back(AnimatedLightRecord{ent, angle, orbitR, baseH, speed, bobAmp});
    }
}

void BuildProceduralCalibrationScene(ForwardPlusRenderer& renderer,
                                     Scene& scene,
                                     AABB& outBounds) {
    auto& reg = scene.GetRegistry();

    // Meshes (24x48 UV sphere -> ~2,208 tris, 4 LODs + multiple meshlets)
    const MeshData planeMesh  = CreatePlaneMesh(24.0f, 24.0f, 8.0f);
    const MeshData sphereMesh = CreateUvSphereMesh(24U, 48U, 0.5f);
    const MeshData cubeMesh   = CreateUnitCubeMesh();

    const u32 planeId  = renderer.RegisterMesh(planeMesh);
    const u32 sphereId = renderer.RegisterMesh(sphereMesh);
    const u32 cubeId   = renderer.RegisterMesh(cubeMesh);

    // Checkerboard floor material
    const ImageData checkerImg  = CreateCheckerboardImage(256U, 256U, 32U);
    const u32       checkerSlot = renderer.RegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "FloorChecker");
    MaterialData    floorMat{};
    floorMat.name            = "FloorDielectric";
    floorMat.baseColorFactor = Vec4{0.85f, 0.87f, 0.90f, 1.0f};
    floorMat.metallicFactor  = 0.0f;
    floorMat.roughnessFactor = 0.72f;
    const u32 floorMatId = renderer.RegisterMaterial(floorMat, checkerSlot);

    const Entity floorEnt = scene.CreateEntity("FloorPlane");
    reg.get<TransformComponent>(floorEnt).local.position = Vec3{0.0f, 0.0f, 0.0f};
    reg.emplace<MeshComponent>(floorEnt, MeshComponent{planeId, floorMatId, planeMesh.localBounds, true});
    scene.MarkTransformDirty(floorEnt);

    // 5x5 PBR metallic/roughness calibration sphere grid
    constexpr u32 kGrid = 5U;
    constexpr f32 kStep = 1.65f;
    for (u32 row = 0U; row < kGrid; ++row) {
        const f32 roughness = 0.08f + (0.87f * static_cast<f32>(row)) / static_cast<f32>(kGrid - 1U);
        for (u32 col = 0U; col < kGrid; ++col) {
            const f32 metallic = static_cast<f32>(col) / static_cast<f32>(kGrid - 1U);

            MaterialData m{};
            m.name            = "PbrSphere_" + std::to_string(row) + "_" + std::to_string(col);
            m.baseColorFactor = Vec4{0.92f - 0.15f * metallic, 0.68f + 0.12f * metallic, 0.34f + 0.25f * (1.0f - metallic), 1.0f};
            m.metallicFactor  = metallic;
            m.roughnessFactor = roughness;
            const u32 matId   = renderer.RegisterMaterial(m);

            const f32 x = (static_cast<f32>(col) - 2.0f) * kStep;
            const f32 z = (static_cast<f32>(row) - 2.0f) * kStep;
            const Entity sphereEnt = scene.CreateEntity(m.name.c_str());
            reg.get<TransformComponent>(sphereEnt).local.position = Vec3{x, 0.65f, z};
            reg.emplace<MeshComponent>(sphereEnt, MeshComponent{sphereId, matId, sphereMesh.localBounds, true});
            scene.MarkTransformDirty(sphereEnt);
        }
    }

    // 4 HDR emissive posts around the sphere grid to drive Bloom
    const std::array<Vec3, 4> postPositions{{
        Vec3{-5.0f, 1.1f, -5.0f},
        Vec3{ 5.0f, 1.1f, -5.0f},
        Vec3{ 5.0f, 1.1f,  5.0f},
        Vec3{-5.0f, 1.1f,  5.0f}
    }};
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
        const u32 matId    = renderer.RegisterMaterial(em);

        const Entity postEnt = scene.CreateEntity(em.name.c_str());
        auto&        tf      = reg.get<TransformComponent>(postEnt);
        tf.local.position    = postPositions[i];
        tf.local.scale       = Vec3{0.45f, 2.2f, 0.45f};
        reg.emplace<MeshComponent>(postEnt, MeshComponent{cubeId, matId, cubeMesh.localBounds, true});
        scene.MarkTransformDirty(postEnt);
    }

    outBounds = AABB{Vec3{-6.5f, 0.0f, -6.5f}, Vec3{6.5f, 2.5f, 6.5f}};
}

} // namespace

int main(int argc, char** argv) {
    const SandboxOptions opts = ParseSandboxArgs(argc, argv);

    IX_LOG_INFO("ForwardPlusSandbox",
                "Starting Ixion Forward+ Interactive Sandbox (100%% Ixion::Render + Ixion::RHI, zero raw graphics API calls)...");
    IX_LOG_INFO("ForwardPlusSandbox",
                "Controls: RMB+Drag=Look | WASD/Space/Ctrl=Move | Up/Down=Zoom | Left/Right=Orbit/FreeFly | Enter=CycleView | M=CycleGeoPath | H=ToggleHiZ | F=FreezeCullCam | Shift+Enter=Bloom | Ctrl+Enter=CSM | Shift+Left=ZPrepass | Shift+Right=IBL | ESC=Exit");

    WindowDesc winDesc{};
    winDesc.title     = "Ixion Engine - Forward+ PBR/IBL/CSM/Bloom Sandbox (Enter: View, Shift+Enter: Bloom, Ctrl+Enter: CSM, ESC: Exit)";
    winDesc.width     = 1280U;
    winDesc.height    = 720U;
    winDesc.resizable = true;
    winDesc.headless  = false;

    auto window = CreatePlatformWindow(winDesc);
    if (!window) {
        IX_LOG_ERROR("ForwardPlusSandbox", "Failed to create platform window.");
        return 1;
    }

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = RhiBackend::Vulkan;
    devDesc.appName           = "IxionForwardPlusSandbox";
    devDesc.enableValidation  = opts.enableValidation;
    devDesc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(devDesc);
    if (!device) {
        IX_LOG_ERROR("ForwardPlusSandbox", "Failed to create RHI device.");
        return 1;
    }

    TierConfigOverride tierOverride{};
    (void)ParseTierOverrideFromArgs(argc, argv, tierOverride);
    HardwareCapabilities hw = ProbeHardwareCapabilities();
    hw.gpu                  = device->GetGpuCapabilities();
    const TierPolicy policy = ResolveTierPolicy(hw, tierOverride);
    LogCapabilitiesSummary(hw, policy);

    // Swapchain without redundant depth buffer (ForwardPlusRenderer manages transient sceneDepth inside RenderGraph)
    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle    = window->GetNativeHandle();
    scDesc.width           = window->GetWidth();
    scDesc.height          = window->GetHeight();
    scDesc.presentMode     = RhiPresentMode::Mailbox;
    scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;
    scDesc.enableDepth     = false;

    auto swapchain = device->CreateSwapchain(scDesc);
    if (!swapchain) {
        IX_LOG_ERROR("ForwardPlusSandbox", "Failed to create RHI swapchain.");
        return 1;
    }

    // Load precompiled Ixion::Render SPIR-V shaders
    ForwardPlusShaderStorage shaderStorage{};
    std::string              shaderErr{};
    if (!LoadForwardPlusShadersFromDirectory(IXION_RENDER_SHADER_DIR, shaderStorage, &shaderErr)) {
        IX_LOG_ERROR("ForwardPlusSandbox", "Failed to load Forward+ shaders: %s", shaderErr.c_str());
        return 1;
    }

    ForwardPlusRendererConfig rendererCfg{};
    rendererCfg.width               = swapchain->GetWidth();
    rendererCfg.height              = swapchain->GetHeight();
    rendererCfg.outputFormat        = swapchain->GetFormat();
    rendererCfg.tierPolicy          = policy;
    rendererCfg.maxMaterials        = kMaxBindlessMaterials;
    rendererCfg.bloomMipCount       = policy.enableBloom ? 5U : 0U;
    rendererCfg.enableGpuTimestamps = true;

    ForwardPlusRenderer renderer;
    if (!renderer.Initialize(*device, rendererCfg, shaderStorage.View())) {
        IX_LOG_ERROR("ForwardPlusSandbox", "Failed to initialize ForwardPlusRenderer.");
        return 1;
    }

    // Optional HDR environment map (falls back to 512x256 procedural sky)
    {
        HdrImageData envHdr{};
        bool         loadedHdr = false;
        if (!opts.hdrPath.empty()) {
            std::string hdrErr{};
            if (LoadHdrImageFromFile(opts.hdrPath, envHdr, &hdrErr)) {
                loadedHdr = true;
                IX_LOG_INFO("ForwardPlusSandbox", "Loaded HDR environment '%s' (%ux%u).",
                            opts.hdrPath.c_str(), envHdr.width, envHdr.height);
            } else {
                IX_LOG_WARN("ForwardPlusSandbox", "Failed to load HDR '%s' (%s); using procedural sky.",
                            opts.hdrPath.c_str(), hdrErr.c_str());
            }
        }
        if (!loadedHdr) {
            envHdr = CreateProceduralSkyHdrImage(512U, 256U, Vec3{0.45f, 0.80f, 0.35f});
        }
        if (!renderer.SetEnvironmentHdr(envHdr)) {
            IX_LOG_WARN("ForwardPlusSandbox", "SetEnvironmentHdr failed; continuing with initial IBL.");
        }
    }

    // Build ECS Scene from --scene=<path> or procedural 5x5 PBR calibration scene
    Scene scene{};
    AABB  sceneBounds{};
    bool  loadedGltf = false;

    if (!opts.scenePath.empty()) {
        GltfSceneData gltfScene{};
        std::string   gltfErr{};
        if (LoadGltfSceneFromFile(opts.scenePath, gltfScene, &gltfErr)) {
            const GltfUploadResult upload = renderer.UploadGltfSceneAssets(gltfScene);
            if (upload.success && PopulateSceneFromGltf(gltfScene, scene)) {
                loadedGltf  = true;
                sceneBounds = gltfScene.sceneBounds;
                IX_LOG_INFO("ForwardPlusSandbox",
                            "Loaded glTF scene '%s': primitives=%u, materials=%u, textures=%u, nodes=%zu.",
                            opts.scenePath.c_str(),
                            upload.uploadedMeshes,
                            upload.uploadedMaterials,
                            upload.uploadedTextures,
                            gltfScene.nodes.size());
            } else {
                IX_LOG_WARN("ForwardPlusSandbox",
                            "Failed uploading/populating glTF scene '%s'; falling back to procedural PBR scene.",
                            opts.scenePath.c_str());
            }
        } else {
            IX_LOG_WARN("ForwardPlusSandbox",
                        "Failed loading glTF scene '%s' (%s); falling back to procedural PBR scene.",
                        opts.scenePath.c_str(), gltfErr.c_str());
        }
    }

    bool                         builtStressScene = false;
    IndustrialStressSceneSummary stressSummary{};

    if (!loadedGltf) {
        if (opts.stressScene) {
            IndustrialStressSceneDesc stressDesc{};
            stressDesc.gridX              = opts.stressGrid;
            stressDesc.gridZ              = opts.stressGrid;
            stressDesc.levelsY            = 2U;
            stressDesc.occluderWallCount  = 16U;
            stressDesc.dynamicPointLights = 32U;
            if (BuildIndustrialStressScene(scene, renderer, stressDesc, &stressSummary)) {
                builtStressScene = true;
                sceneBounds      = stressSummary.sceneBounds;
            } else {
                IX_LOG_WARN("ForwardPlusSandbox", "BuildIndustrialStressScene failed; falling back to 5x5 PBR scene.");
                BuildProceduralCalibrationScene(renderer, scene, sceneBounds);
            }
        } else {
            BuildProceduralCalibrationScene(renderer, scene, sceneBounds);
        }
    }

    const Vec3 sceneCenter = sceneBounds.IsValid() ? sceneBounds.Center() : Vec3{0.0f, 0.5f, 0.0f};
    const Vec3 sceneSize   = sceneBounds.IsValid() ? sceneBounds.Size() : Vec3{10.0f, 4.0f, 10.0f};
    const f32  sceneRadius = std::max(glm::length(sceneSize) * 0.5f, 1.0f);

    std::vector<AnimatedLightRecord> animatedLights;
    if (!builtStressScene) {
        // Primary directional sun light with shadows
        const Entity sunEnt = scene.CreateEntity("SunDirectionalLight");
        auto&        sunTf  = scene.GetRegistry().get<TransformComponent>(sunEnt);
        sunTf.local.rotation = MakeRotationFromForward(glm::normalize(Vec3{-0.45f, -0.80f, -0.35f}));
        scene.MarkTransformDirty(sunEnt);

        LightComponent sunLight{};
        sunLight.type        = LightType::Directional;
        sunLight.color       = Vec3{1.0f, 0.96f, 0.90f};
        sunLight.intensity   = 3.2f;
        sunLight.castShadows = true;
        sunLight.enabled     = true;
        scene.GetRegistry().emplace<LightComponent>(sunEnt, sunLight);

        // Animated local point lights for Clustered Forward+
        AddAnimatedPointLights(scene, sceneCenter, sceneRadius, opts.demoLights, animatedLights);
    } else {
        const auto& reg  = scene.GetRegistry();
        const auto  view = reg.view<const TransformComponent, const LightComponent>();
        u32         idx  = 0U;
        for (const Entity ent : view) {
            if (view.get<const LightComponent>(ent).type != LightType::Point) {
                continue;
            }
            const Vec3 p     = view.get<const TransformComponent>(ent).local.position;
            const Vec3 delta = p - sceneCenter;
            const f32  r     = std::max(std::sqrt(delta.x * delta.x + delta.z * delta.z), 2.0f);
            const f32  ang   = std::atan2(delta.z, delta.x);
            const f32  speed = ((idx % 2U) == 0U ? 1.0f : -1.0f) * (0.20f + 0.06f * static_cast<f32>(idx % 4U));
            animatedLights.push_back(AnimatedLightRecord{ent, ang, r, p.y, speed, 0.45f});
            ++idx;
        }
    }
    scene.UpdateWorldTransforms();

    // Auto-framed Camera + Controller
    Camera           camera{};
    CameraController controller{};
    const f32        initAspect = static_cast<f32>(swapchain->GetWidth()) / static_cast<f32>(swapchain->GetHeight());
    const f32        nearPlane  = builtStressScene ? 0.1f : std::clamp(sceneRadius * 0.005f, 0.02f, 0.5f);
    const f32        farPlane   = std::max(sceneRadius * 25.0f, 250.0f);
    (void)camera.SetPerspective(math::ToRadians(55.0f), initAspect, nearPlane, farPlane);

    if (builtStressScene) {
        controller.mode             = opts.startFreeFly ? CameraControlMode::FreeFly : CameraControlMode::FreeFly;
        controller.orbitTarget      = stressSummary.recommendedCameraTarget;
        controller.orbitDistance    = std::max(glm::length(stressSummary.recommendedCameraPos - stressSummary.recommendedCameraTarget), 4.0f);
        controller.minOrbitDistance = 0.5f;
        controller.maxOrbitDistance = std::max(sceneRadius * 10.0f, 150.0f);
        controller.moveSpeed        = 16.0f;
        controller.zoomSpeed        = 12.0f;
        camera.SetPosition(stressSummary.recommendedCameraPos);
        camera.LookAt(stressSummary.recommendedCameraTarget);
    } else {
        controller.mode             = opts.startFreeFly ? CameraControlMode::FreeFly : CameraControlMode::Orbit;
        controller.orbitTarget      = sceneCenter;
        controller.orbitDistance    = std::max(sceneRadius * 1.85f, 2.5f);
        controller.minOrbitDistance = std::max(sceneRadius * 0.15f, 0.35f);
        controller.maxOrbitDistance = std::max(sceneRadius * 10.0f, 50.0f);
        controller.moveSpeed        = std::clamp(sceneRadius * 0.85f, 2.5f, 30.0f);
        controller.zoomSpeed        = std::clamp(sceneRadius * 0.9f, 1.5f, 25.0f);

        camera.SetPosition(sceneCenter + Vec3{0.0f, sceneRadius * 0.55f, controller.orbitDistance});
        camera.LookAt(sceneCenter);
    }

    // Frame config initialized from TierPolicy + CLI overrides
    ViewPreset             activeView = opts.initialView;
    ForwardPlusFrameConfig frameCfg{};
    ApplyViewPreset(activeView, frameCfg);
    frameCfg.shadows.enabled            = policy.enableShadows && !opts.noShadows;
    frameCfg.shadows.maxShadowDistance  = std::clamp(sceneRadius * 4.5f, 18.0f, 250.0f);
    frameCfg.shadows.zPadding           = std::clamp(sceneRadius * 1.5f, 12.0f, 100.0f);
    frameCfg.postProcess.bloomEnabled   = policy.enableBloom && !opts.noBloom;
    frameCfg.postProcess.bloomIntensity = 0.12f;
    frameCfg.postProcess.bloomThreshold = 1.0f;
    frameCfg.postProcess.exposure       = 1.0f;
    frameCfg.enableIbl                  = !opts.noIbl;
    frameCfg.enableDepthPrepass         = opts.forceTbdr ? false : policy.enableDepthPrepass;
    frameCfg.enableFrustumCulling       = true;
    frameCfg.forcedLod                  = opts.forcedLod;
    frameCfg.enableMeshletCulling       = !opts.noMeshletCull;
    frameCfg.lodMaxPixelError           = opts.lodMaxPixelError;
    frameCfg.geometryPath               = opts.geometryPath;
    frameCfg.enableHiZCulling           = opts.enableHiZ && renderer.SupportsHiZCulling();
    frameCfg.enableTwoPhaseHiZ          = !opts.noTwoPhase;
    frameCfg.forceIndirectFallback      = opts.indirectFallback;
    frameCfg.freezeCullingCamera        = opts.freezeCull;

    InputState              input{};
    bool                    needsResize      = false;
    u64                     presentedFrames  = 0ULL;
    f32                     elapsedSeconds   = 0.0f;
    f64                     accumCpuMs       = 0.0;
    u64                     accumFrames      = 0ULL;
    u32                     lastSubmittedSlot = 0U;
    bool                    hasMetrics       = false;
    ForwardPlusFrameMetrics latestMetrics{};

    auto lastFrameTime   = std::chrono::steady_clock::now();
    auto lastMetricsTime = lastFrameTime;

    while (window->IsOpen()) {
        const auto frameStart = std::chrono::steady_clock::now();
        const f32  dt         = std::clamp(std::chrono::duration<f32>(frameStart - lastFrameTime).count(), 0.0001f, 0.1f);
        lastFrameTime         = frameStart;
        elapsedSeconds += dt;
        frameCfg.timeSeconds = elapsedSeconds;

        window->PollEvents(input);

        if (input.IsKeyPressed(KeyCode::Escape)) {
            window->RequestClose();
            break;
        }

        const bool shiftDown = input.IsKeyDown(KeyCode::LeftShift);
        const bool ctrlDown  = input.IsKeyDown(KeyCode::LeftCtrl);

        // Live toggles strictly mapped onto Platform/Input.h keys
        if (input.IsKeyPressed(KeyCode::Enter)) {
            if (shiftDown) {
                frameCfg.postProcess.bloomEnabled = !frameCfg.postProcess.bloomEnabled;
                IX_LOG_INFO("ForwardPlusSandbox", "Bloom toggled: %s",
                            frameCfg.postProcess.bloomEnabled ? "ON" : "OFF");
            } else if (ctrlDown) {
                frameCfg.shadows.enabled = !frameCfg.shadows.enabled;
                IX_LOG_INFO("ForwardPlusSandbox", "CSM Shadows toggled: %s",
                            frameCfg.shadows.enabled ? "ON" : "OFF");
            } else {
                activeView = static_cast<ViewPreset>((static_cast<u32>(activeView) + 1U) % 6U);
                ApplyViewPreset(activeView, frameCfg);
                IX_LOG_INFO("ForwardPlusSandbox", "Visualization switched to: %s", ViewPresetName(activeView));
            }
        }

        if (input.IsKeyPressed(KeyCode::M)) {
            constexpr std::array<GeometryPipelinePath, 4> kCycleOrder{{
                GeometryPipelinePath::PrimaryVertex,
                GeometryPipelinePath::PrimaryVertexGpuDriven,
                GeometryPipelinePath::OpportunisticMeshShader,
                GeometryPipelinePath::OpportunisticMeshShaderIndirect
            }};
            GeometryPipelinePath resolvedCurrent = frameCfg.geometryPath;
            if (resolvedCurrent == GeometryPipelinePath::Auto) {
                resolvedCurrent = renderer.SupportsMeshShaderPath()
                                      ? GeometryPipelinePath::OpportunisticMeshShader
                                      : GeometryPipelinePath::PrimaryVertex;
            }
            usize curIdx = 0U;
            for (usize i = 0U; i < kCycleOrder.size(); ++i) {
                if (kCycleOrder[i] == resolvedCurrent) {
                    curIdx = i;
                    break;
                }
            }
            frameCfg.geometryPath = kCycleOrder[(curIdx + 1U) % kCycleOrder.size()];
            IX_LOG_INFO("ForwardPlusSandbox", "Geometry path switched to: %s", ToString(frameCfg.geometryPath));
        }

        if (input.IsKeyPressed(KeyCode::H)) {
            if (renderer.SupportsHiZCulling()) {
                frameCfg.enableHiZCulling = !frameCfg.enableHiZCulling;
                IX_LOG_INFO("ForwardPlusSandbox", "Hi-Z Occlusion Culling toggled: %s (Two-Phase=%s)",
                            frameCfg.enableHiZCulling ? "ON" : "OFF",
                            frameCfg.enableTwoPhaseHiZ ? "ON" : "OFF");
            } else {
                IX_LOG_WARN("ForwardPlusSandbox", "Hi-Z Occlusion Culling unavailable on active renderer.");
            }
        }

        if (input.IsKeyPressed(KeyCode::F)) {
            frameCfg.freezeCullingCamera = !frameCfg.freezeCullingCamera;
            IX_LOG_INFO("ForwardPlusSandbox", "Freeze Culling Camera toggled: %s",
                        frameCfg.freezeCullingCamera ? "FROZEN" : "LIVE");
        }

        if (input.IsKeyPressed(KeyCode::Left)) {
            if (shiftDown) {
                frameCfg.enableDepthPrepass = !frameCfg.enableDepthPrepass;
                IX_LOG_INFO("ForwardPlusSandbox", "Z-Prepass toggled: %s (%s)",
                            frameCfg.enableDepthPrepass ? "ON" : "OFF",
                            frameCfg.enableDepthPrepass ? "IMR" : "TBDR");
            } else {
                controller.mode = (controller.mode == CameraControlMode::Orbit)
                                      ? CameraControlMode::FreeFly
                                      : CameraControlMode::Orbit;
                IX_LOG_INFO("ForwardPlusSandbox", "Camera mode: %s",
                            (controller.mode == CameraControlMode::Orbit) ? "Orbit" : "FreeFly");
            }
        }

        if (input.IsKeyPressed(KeyCode::Right)) {
            if (shiftDown) {
                frameCfg.enableIbl = !frameCfg.enableIbl;
                IX_LOG_INFO("ForwardPlusSandbox", "IBL toggled: %s", frameCfg.enableIbl ? "ON" : "OFF");
            } else {
                controller.mode = (controller.mode == CameraControlMode::Orbit)
                                      ? CameraControlMode::FreeFly
                                      : CameraControlMode::Orbit;
                IX_LOG_INFO("ForwardPlusSandbox", "Camera mode: %s",
                            (controller.mode == CameraControlMode::Orbit) ? "Orbit" : "FreeFly");
            }
        }

        // Camera update
        CameraControlInput camInput{};
        camInput.moveForward = (input.IsKeyDown(KeyCode::W) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::S) ? 1.0f : 0.0f);
        camInput.moveRight   = (input.IsKeyDown(KeyCode::D) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::A) ? 1.0f : 0.0f);
        camInput.moveUp      = (input.IsKeyDown(KeyCode::Space) ? 1.0f : 0.0f) - (ctrlDown ? 1.0f : 0.0f);
        camInput.zoomDelta   = ((input.IsKeyDown(KeyCode::Up) ? 1.0f : 0.0f) - (input.IsKeyDown(KeyCode::Down) ? 1.0f : 0.0f)) * dt;
        camInput.sprint      = shiftDown;
        camInput.lookActive  = input.IsMouseButtonDown(MouseButton::Right);
        if (camInput.lookActive) {
            camInput.lookDeltaX = input.GetMouseDeltaX();
            camInput.lookDeltaY = input.GetMouseDeltaY();
        }
        controller.Update(camera, camInput, dt);

        // Animate orbiting local point lights
        auto& reg = scene.GetRegistry();
        for (const AnimatedLightRecord& al : animatedLights) {
            const f32 ang     = al.baseAngle + elapsedSeconds * al.speed;
            auto&     tf      = reg.get<TransformComponent>(al.entity);
            tf.local.position = Vec3{
                sceneCenter.x + std::cos(ang) * al.orbitRadius,
                al.baseHeight + std::sin(elapsedSeconds * 1.4f + al.baseAngle) * al.bobAmp,
                sceneCenter.z + std::sin(ang) * al.orbitRadius
            };
            scene.MarkTransformDirty(al.entity);
        }
        scene.UpdateWorldTransforms();

        if (window->ConsumeResizedFlag()) {
            needsResize = true;
        }

        if (window->IsMinimized() || window->GetWidth() == 0U || window->GetHeight() == 0U) {
            (void)swapchain->Resize(0U, 0U);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (needsResize) {
            const RhiResult r = swapchain->Resize(window->GetWidth(), window->GetHeight());
            if (r == RhiResult::Minimized) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (r == RhiResult::Error) {
                IX_LOG_ERROR("ForwardPlusSandbox", "Swapchain resize failed.");
                break;
            }
            if (!renderer.OnResize(swapchain->GetWidth(), swapchain->GetHeight())) {
                IX_LOG_ERROR("ForwardPlusSandbox", "ForwardPlusRenderer::OnResize failed.");
                break;
            }
            (void)camera.SetAspectRatio(static_cast<f32>(swapchain->GetWidth()) / static_cast<f32>(swapchain->GetHeight()));
            needsResize = false;
        }

        u32 imageIndex = 0U;
        const RhiResult acquireRes = swapchain->AcquireNextImage(imageIndex);
        if (acquireRes == RhiResult::Minimized) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (acquireRes == RhiResult::OutOfDate) {
            needsResize = true;
            continue;
        }
        if (acquireRes == RhiResult::Error) {
            IX_LOG_ERROR("ForwardPlusSandbox", "AcquireNextImage failed.");
            break;
        }

        // Current slot's fence was just awaited inside AcquireNextImage -> safe to harvest its completed GPU timings
        const u32 currentSlot = swapchain->GetCurrentFrameIndex();
        if (presentedFrames >= static_cast<u64>(swapchain->GetMaxFramesInFlight())) {
            if (renderer.CollectFrameMetrics(currentSlot, latestMetrics)) {
                hasMetrics = true;
            }
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        if (cmd == nullptr) {
            IX_LOG_ERROR("ForwardPlusSandbox", "BeginCommandList failed.");
            break;
        }

        if (!renderer.RenderToSwapchain(*cmd, *swapchain, imageIndex, scene, camera, frameCfg)) {
            IX_LOG_ERROR("ForwardPlusSandbox", "ForwardPlusRenderer::RenderToSwapchain failed.");
            break;
        }

        if (!cmd->End() || !device->SubmitCommandList(cmd, swapchain.get(), imageIndex)) {
            IX_LOG_ERROR("ForwardPlusSandbox", "CommandList End or Submit failed.");
            break;
        }

        lastSubmittedSlot = currentSlot;

        const RhiResult presentRes = swapchain->Present(imageIndex);
        if (presentRes == RhiResult::OutOfDate || presentRes == RhiResult::Suboptimal ||
            acquireRes == RhiResult::Suboptimal) {
            needsResize = true;
        } else if (presentRes == RhiResult::Error) {
            IX_LOG_ERROR("ForwardPlusSandbox", "Present failed.");
            break;
        }

        const auto frameEnd = std::chrono::steady_clock::now();
        accumCpuMs += std::chrono::duration<f64, std::milli>(frameEnd - frameStart).count();
        ++accumFrames;
        ++presentedFrames;

        if (opts.metricsInterval > 0ULL && (presentedFrames % opts.metricsInterval) == 0ULL && hasMetrics) {
            const f64 elapsedWallSec = std::max(
                std::chrono::duration<f64>(frameEnd - lastMetricsTime).count(), 1e-6);
            const f64 fps      = static_cast<f64>(accumFrames) / elapsedWallSec;
            const f64 avgCpuMs = accumCpuMs / static_cast<f64>(std::max<u64>(accumFrames, 1ULL));
            LogTelemetry(presentedFrames, fps, avgCpuMs, latestMetrics, frameCfg, activeView);
            lastMetricsTime = frameEnd;
            accumCpuMs      = 0.0;
            accumFrames     = 0ULL;
        }

        if (opts.maxFrames > 0ULL && presentedFrames >= opts.maxFrames) {
            window->RequestClose();
            break;
        }
    }

    device->WaitIdle();

    // Print final metrics summary on exit
    if (presentedFrames > 0ULL) {
        if (renderer.CollectFrameMetrics(lastSubmittedSlot, latestMetrics)) {
            hasMetrics = true;
        }
        if (hasMetrics) {
            const auto nowWall = std::chrono::steady_clock::now();
            const f64  wallSec = std::max(std::chrono::duration<f64>(nowWall - lastMetricsTime).count(), 1e-6);
            const f64  fps     = static_cast<f64>(std::max<u64>(accumFrames, 1ULL)) / wallSec;
            const f64  cpuMs   = accumCpuMs / static_cast<f64>(std::max<u64>(accumFrames, 1ULL));
            LogTelemetry(presentedFrames, fps, cpuMs, latestMetrics, frameCfg, activeView);
        }
    }

    renderer.Shutdown();
    swapchain.reset();

    const RhiResourceStats stats = device->GetResourceStats();
    IX_LOG_INFO("ForwardPlusSandbox",
                "Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu",
                static_cast<unsigned long long>(presentedFrames),
                stats.HasLeaks() ? "YES" : "NO",
                stats.allocatedGpuBytes);

    device.reset();
    window.reset();
    return (stats.HasLeaks() || stats.allocatedGpuBytes != 0U) ? 1 : 0;
}
