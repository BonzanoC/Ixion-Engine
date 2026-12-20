#include "EditorApp.h"

#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/AssetLoader.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/ScenePicking.h"
#include "ixion/render/IndustrialStressScene.h"

#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>
#include <unordered_map>

namespace ixion {
namespace {

bool LoadSpirvFile(const std::string& path, std::vector<u32>& outWords) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }
    const std::streamsize byteSize = file.tellg();
    if (byteSize <= 0 || (byteSize % 4) != 0) {
        return false;
    }
    outWords.resize(static_cast<usize>(byteSize / 4));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(outWords.data()), byteSize);
    return file.good();
}

Quat MakeRotationFromForward(const Vec3& desiredForward) noexcept {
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

bool ContainsCaseInsensitive(const char* haystack, const char* needle) noexcept {
    if (needle == nullptr || needle[0] == '\0') {
        return true;
    }
    if (haystack == nullptr || haystack[0] == '\0') {
        return false;
    }
    const usize needleLen = std::strlen(needle);
    for (const char* p = haystack; *p != '\0'; ++p) {
        usize matched = 0U;
        while (matched < needleLen && p[matched] != '\0') {
            const unsigned char hc = static_cast<unsigned char>(p[matched]);
            const unsigned char nc = static_cast<unsigned char>(needle[matched]);
            if (std::tolower(hc) != std::tolower(nc)) {
                break;
            }
            ++matched;
        }
        if (matched == needleLen) {
            return true;
        }
    }
    return false;
}

bool HasAnyPrimaryCamera(const Scene& scene) noexcept {
    const auto& reg  = scene.GetRegistry();
    const auto  view = reg.view<const CameraComponent>();
    for (const Entity e : view) {
        if (view.get<const CameraComponent>(e).isPrimary) {
            return true;
        }
    }
    return false;
}

struct ModuleDescriptor {
    ProjectModuleFlags flag;
    bool               editorOnly;
    const char*        description;
};

constexpr std::array<ModuleDescriptor, 8> kModuleDescriptors{{
    {ProjectModuleFlags::Core,           false, "Mandatory deterministic core runtime, ECS, and allocators."},
    {ProjectModuleFlags::Render3D,       false, "Forward+ 3D PBR renderer, mesh/light pipeline, and offscreen viewport."},
    {ProjectModuleFlags::CsmShadows,     false, "4-cascade Cascaded Shadow Maps for directional lights."},
    {ProjectModuleFlags::BloomHdr,       false, "Dual-filter HDR bloom pyramid and ACES Filmic tonemapping."},
    {ProjectModuleFlags::IblEnvironment, false, "Image-Based Lighting (irradiance, prefiltered env, BRDF LUT)."},
    {ProjectModuleFlags::Telemetry,      false, "Industrial telemetry channels and digital-twin streaming hooks."},
    {ProjectModuleFlags::EditorImPlot,   true,  "Optional Editor-only plotting widgets (zero runtime footprint)."},
    {ProjectModuleFlags::EditorImGuizmo, true,  "Optional Editor-only 3D transform gizmos (zero runtime footprint)."}
}};

} // namespace

EditorApp::~EditorApp() {
    Shutdown();
}

Scene& EditorApp::GetActiveScene() noexcept {
    return m_playController.IsPlaying() ? m_playController.GetPlayScene() : m_scene;
}

const Scene& EditorApp::GetActiveScene() const noexcept {
    return m_playController.IsPlaying() ? m_playController.GetPlayScene() : m_scene;
}

EditorLaunchOptions EditorApp::ParseArgs(int argc, char** argv) noexcept {
    EditorLaunchOptions opts{};
    (void)ParseTierOverrideFromArgs(argc, argv, opts.tierOverride);
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strncmp(arg, "--project=", 10) == 0) {
            opts.projectPath = arg + 10;
        } else if (std::strncmp(arg, "--scene=", 8) == 0) {
            opts.scenePath = arg + 8;
        } else if (std::strncmp(arg, "--hdr=", 6) == 0) {
            opts.hdrPath = arg + 6;
        } else if (std::strcmp(arg, "--wireframe") == 0) {
            opts.startWireframe = true;
        } else if (std::strcmp(arg, "--stress-scene") == 0) {
            opts.startStressScene = true;
        } else if (std::strcmp(arg, "--gpu-driven") == 0) {
            opts.initialGeometryPath = GeometryPipelinePath::PrimaryVertexGpuDriven;
        } else if (std::strcmp(arg, "--mesh-shader-indirect") == 0) {
            opts.initialGeometryPath = GeometryPipelinePath::OpportunisticMeshShaderIndirect;
        } else if (std::strcmp(arg, "--mesh-shader") == 0) {
            opts.initialGeometryPath = GeometryPipelinePath::OpportunisticMeshShader;
        } else if (std::strcmp(arg, "--primary-vertex") == 0) {
            opts.initialGeometryPath = GeometryPipelinePath::PrimaryVertex;
        } else if (std::strcmp(arg, "--hiz") == 0) {
            opts.enableHiZ = true;
        } else if (std::strcmp(arg, "--no-two-phase") == 0) {
            opts.disableTwoPhase = true;
        } else if (std::strcmp(arg, "--indirect-fallback") == 0) {
            opts.forceIndirectFallback = true;
        } else if (std::strcmp(arg, "--freeze-cull") == 0) {
            opts.freezeCull = true;
        } else if (std::strcmp(arg, "--validation") == 0) {
            opts.enableValidation = true;
        } else if (std::strcmp(arg, "--no-validation") == 0) {
            opts.enableValidation = false;
        } else if (std::strncmp(arg, "--max-frames=", 13) == 0) {
            const long long val = std::strtoll(arg + 13, nullptr, 10);
            if (val > 0LL) {
                opts.maxFrames = static_cast<u64>(val);
            }
        }
    }
    return opts;
}

void EditorApp::EnsureBuiltinPrimitiveMetadata() noexcept {
    m_sceneMeta.meshPrimitiveKinds.clear();
    if (m_primitiveSphereMeshId > 0U) {
        m_sceneMeta.meshPrimitiveKinds.emplace_back(m_primitiveSphereMeshId, "sphere");
    }
    if (m_primitiveCubeMeshId > 0U) {
        m_sceneMeta.meshPrimitiveKinds.emplace_back(m_primitiveCubeMeshId, "cube");
    }
    if (m_primitivePlaneMeshId > 0U) {
        m_sceneMeta.meshPrimitiveKinds.emplace_back(m_primitivePlaneMeshId, "plane");
    }
}

void EditorApp::SyncSerializedMaterialsMetadata() noexcept {
    m_sceneMeta.materials.clear();
    if (!m_sceneMeta.sourceGltf.empty()) {
        return;
    }

    const u32 matCount = m_renderer.GetMaterialCount();
    if (matCount <= 1U) {
        return;
    }

    m_sceneMeta.materials.reserve(static_cast<usize>(matCount - 1U));
    for (u32 id = 1U; id < matCount; ++id) {
        const MaterialData* mat = m_renderer.GetMaterialData(id);
        if (mat == nullptr) {
            continue;
        }
        SerializedMaterialEntry entry{};
        entry.materialAssetId   = id;
        entry.name              = mat->name;
        entry.baseColorFactor   = mat->baseColorFactor;
        entry.metallicFactor    = mat->metallicFactor;
        entry.roughnessFactor   = mat->roughnessFactor;
        entry.emissiveFactor    = mat->emissiveFactor;
        entry.occlusionStrength = mat->occlusionStrength;
        entry.alphaMode         = mat->alphaMode;
        entry.alphaCutoff       = mat->alphaCutoff;
        entry.doubleSided       = mat->doubleSided;
        entry.proceduralTexture =
            (m_renderer.GetMaterialProceduralTexture(id) == ProceduralTextureKind::Checkerboard)
                ? std::string("checkerboard")
                : std::string("none");
        m_sceneMeta.materials.push_back(std::move(entry));
    }
}

bool EditorApp::Initialize(const EditorLaunchOptions& options) noexcept {
    if (m_initialized) {
        Shutdown();
    }
    m_options = options;

    // 1. Load or create initial ProjectManifest
    if (!m_options.projectPath.empty()) {
        std::string err{};
        if (LoadProjectManifest(m_options.projectPath, m_project, &err)) {
            m_projectFilePath = m_options.projectPath;
            m_statusMessage   = "Loaded project: " + m_project.name;
        } else {
            IX_LOG_WARN("Editor", "Failed to load project '%s' (%s); using default Industrial3D manifest.",
                        m_options.projectPath.c_str(), err.c_str());
            m_project = MakeDefaultProjectManifest("IxionDefaultProject", {}, ProjectTemplate::Industrial3D);
        }
    } else {
        m_project = MakeDefaultProjectManifest("IxionDefaultProject", {}, ProjectTemplate::Industrial3D);
    }

    // 2. Platform window (1600x900 resizable)
    WindowDesc winDesc{};
    winDesc.title     = "Ixion Editor";
    winDesc.width     = 1600U;
    winDesc.height    = 900U;
    winDesc.resizable = true;
    winDesc.headless  = false;

    m_window = CreatePlatformWindow(winDesc);
    if (!m_window || !m_window->IsOpen()) {
        IX_LOG_ERROR("Editor", "Failed to create platform window.");
        Shutdown();
        return false;
    }

    // 3. RHI device (graphics backend abstracted through Ixion::RHI)
    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = RhiBackend::Vulkan;
    devDesc.appName           = "IxionEditor";
    devDesc.enableValidation  = m_options.enableValidation;
    devDesc.preferDiscreteGpu = true;

    m_device = CreateRhiDevice(devDesc);
    if (!m_device) {
        IX_LOG_ERROR("Editor", "Failed to initialize RHI device.");
        Shutdown();
        return false;
    }

    HardwareCapabilities hw = ProbeHardwareCapabilities();
    hw.gpu                  = m_device->GetGpuCapabilities();
    m_tierPolicy            = ResolveTierPolicy(hw, m_options.tierOverride);
    LogCapabilitiesSummary(hw, m_tierPolicy);

    // 4. Swapchain (BGRA8_SRGB, enableDepth = false)
    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle    = m_window->GetNativeHandle();
    scDesc.width           = m_window->GetWidth();
    scDesc.height          = m_window->GetHeight();
    scDesc.presentMode     = RhiPresentMode::Fifo;
    scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;
    scDesc.enableDepth     = false;

    m_swapchain = m_device->CreateSwapchain(scDesc);
    if (!m_swapchain) {
        IX_LOG_ERROR("Editor", "Failed to create swapchain.");
        Shutdown();
        return false;
    }

    // 5. Dear ImGui context + Platform Bridge + ImGui RHI Renderer
    m_imguiContext = ImGui::CreateContext();
    ImGui::SetCurrentContext(m_imguiContext);
    ImGuiIO& io    = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();

    m_imguiBridge.ConfigureIo(io, true);

    std::vector<u32> imguiVertSpirv{};
    std::vector<u32> imguiFragSpirv{};
    const std::string editorShaderDir = IXION_EDITOR_SHADER_DIR;
    if (!LoadSpirvFile(editorShaderDir + "/imgui.vert.spv", imguiVertSpirv) ||
        !LoadSpirvFile(editorShaderDir + "/imgui.frag.spv", imguiFragSpirv)) {
        IX_LOG_ERROR("Editor", "Failed to load ImGui SPIR-V shaders from '%s'.", editorShaderDir.c_str());
        Shutdown();
        return false;
    }

    ImGuiRhiConfig imguiCfg{};
    imguiCfg.colorFormat           = m_swapchain->GetFormat();
    imguiCfg.maxFramesInFlight     = m_swapchain->GetMaxFramesInFlight();
    imguiCfg.maxRegisteredTextures = 64U;

    if (!m_imguiRenderer.Initialize(*m_device, imguiCfg, imguiVertSpirv, imguiFragSpirv)) {
        IX_LOG_ERROR("Editor", "Failed to initialize ImGuiRhiRenderer.");
        Shutdown();
        return false;
    }

    // 6. ForwardPlusRenderer configured for offscreen RGBA8_SRGB Viewport Render-to-Texture
    ForwardPlusShaderStorage renderShaders{};
    std::string              shaderErr{};
    if (!LoadForwardPlusShadersFromDirectory(IXION_RENDER_SHADER_DIR, renderShaders, &shaderErr)) {
        IX_LOG_ERROR("Editor", "Failed to load Forward+ shaders: %s", shaderErr.c_str());
        Shutdown();
        return false;
    }

    m_vpWidth         = 960U;
    m_vpHeight        = 540U;
    m_desiredVpWidth  = m_vpWidth;
    m_desiredVpHeight = m_vpHeight;

    ForwardPlusRendererConfig rendererCfg{};
    rendererCfg.width               = m_vpWidth;
    rendererCfg.height              = m_vpHeight;
    rendererCfg.outputFormat        = RhiFormat::RGBA8_SRGB;
    rendererCfg.tierPolicy          = m_tierPolicy;
    rendererCfg.maxMaterials        = kMaxBindlessMaterials;
    rendererCfg.bloomMipCount       = m_tierPolicy.enableBloom ? 5U : 0U;
    rendererCfg.enableGpuTimestamps = true;

    if (!m_renderer.Initialize(*m_device, rendererCfg, renderShaders.View())) {
        IX_LOG_ERROR("Editor", "Failed to initialize ForwardPlusRenderer.");
        Shutdown();
        return false;
    }

    if (!CreateViewportTextures(m_vpWidth, m_vpHeight)) {
        IX_LOG_ERROR("Editor", "Failed to create offscreen viewport textures.");
        Shutdown();
        return false;
    }

    // Register built-in primitive meshes in deterministic order matching IxionRuntime:
    // ID 1 = sphere (24x48 -> ~2,208 tris, 4 LODs + multiple meshlets), ID 2 = cube, ID 3 = plane
    const MeshData primSphere = CreateUvSphereMesh(24U, 48U, 0.5f);
    const MeshData primCube   = CreateUnitCubeMesh();
    const MeshData primPlane  = CreatePlaneMesh(24.0f, 24.0f, 8.0f);
    m_primitiveSphereMeshId   = m_renderer.RegisterMesh(primSphere);
    m_primitiveCubeMeshId     = m_renderer.RegisterMesh(primCube);
    m_primitivePlaneMeshId    = m_renderer.RegisterMesh(primPlane);
    m_primitiveSphereBounds   = primSphere.localBounds;
    m_primitiveCubeBounds     = primCube.localBounds;
    m_primitivePlaneBounds    = primPlane.localBounds;
    EnsureBuiltinPrimitiveMetadata();

    // 7. Environment HDR (CLI or procedural sky)
    if (!m_options.hdrPath.empty()) {
        (void)LoadEnvironmentHdr(m_options.hdrPath);
    } else {
        (void)m_renderer.SetEnvironmentHdr(CreateProceduralSkyHdrImage(512U, 256U, Vec3{0.45f, 0.80f, 0.35f}));
    }

    // 8. Scene (CLI .ixscene / glTF or procedural 5x5 PBR calibration scene)
    bool loadedExternal = false;
    if (!m_options.scenePath.empty()) {
        const std::filesystem::path p(m_options.scenePath);
        if (p.extension() == ".ixscene") {
            loadedExternal = LoadSceneFromIxSceneFile(m_options.scenePath);
        } else {
            loadedExternal = LoadExternalGltfScene(m_options.scenePath);
        }
    }
    if (!loadedExternal) {
        if (m_options.startStressScene) {
            LoadIndustrialStressScene();
        } else {
            LoadProceduralCalibrationScene();
        }
    }

    // 9. Frame config defaults + CLI overrides
    m_viewPreset = ViewPreset::PbrIbl;
    ApplyViewPreset(m_viewPreset);
    m_frameConfig.enableDepthPrepass       = m_tierPolicy.enableDepthPrepass;
    m_frameConfig.shadows.enabled          = m_tierPolicy.enableShadows;
    m_frameConfig.postProcess.bloomEnabled = m_tierPolicy.enableBloom;
    m_frameConfig.enableIbl                = true;
    m_frameConfig.wireframe                = m_options.startWireframe && m_renderer.SupportsWireframe();
    m_frameConfig.geometryPath             = m_options.initialGeometryPath;
    m_frameConfig.enableHiZCulling         = m_options.enableHiZ && m_renderer.SupportsHiZCulling();
    m_frameConfig.enableTwoPhaseHiZ        = !m_options.disableTwoPhase;
    m_frameConfig.forceIndirectFallback    = m_options.forceIndirectFallback;
    m_frameConfig.freezeCullingCamera      = m_options.freezeCull;
    SyncFrameConfigWithProjectModules();

    m_dockLayoutInitialized  = false;
    m_requestResetDockLayout = false;
    m_initialized            = true;
    return true;
}

bool EditorApp::CreateViewportTextures(u32 width, u32 height) noexcept {
    DestroyViewportTextures();
    if (!m_device || width == 0U || height == 0U) {
        return false;
    }

    const RhiTextureDesc vpDesc{
        width,
        height,
        1U,
        RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
        "EditorViewportColor"
    };

    for (u32 f = 0U; f < kViewportBufferCount; ++f) {
        m_viewportColor[f] = m_device->CreateTexture(vpDesc);
        if (!m_viewportColor[f].IsValid()) {
            DestroyViewportTextures();
            return false;
        }
        m_viewportLayouts[f] = RhiTextureLayout::Undefined;
        m_viewportTexIds[f]  = m_imguiRenderer.RegisterTexture(m_viewportColor[f], true);
        if (m_viewportTexIds[f] == 0ULL) {
            DestroyViewportTextures();
            return false;
        }
    }

    m_vpWidth  = width;
    m_vpHeight = height;
    return true;
}

void EditorApp::DestroyViewportTextures() noexcept {
    for (u32 f = 0U; f < kViewportBufferCount; ++f) {
        if (m_viewportTexIds[f] != 0ULL) {
            m_imguiRenderer.UnregisterTexture(m_viewportTexIds[f]);
            m_viewportTexIds[f] = 0ULL;
        }
        if (m_device && m_viewportColor[f].IsValid()) {
            m_device->DestroyTexture(m_viewportColor[f]);
            m_viewportColor[f] = {};
        }
        m_viewportLayouts[f] = RhiTextureLayout::Undefined;
    }
}

void EditorApp::SyncFrameConfigWithProjectModules() noexcept {
    if (!HasFlag(m_project.enabledModules, ProjectModuleFlags::CsmShadows)) {
        m_frameConfig.shadows.enabled = false;
    }
    if (!HasFlag(m_project.enabledModules, ProjectModuleFlags::BloomHdr)) {
        m_frameConfig.postProcess.bloomEnabled = false;
    }
    if (!HasFlag(m_project.enabledModules, ProjectModuleFlags::IblEnvironment)) {
        m_frameConfig.enableIbl = false;
    }
}

void EditorApp::ApplyViewPreset(ViewPreset preset) noexcept {
    m_viewPreset                        = preset;
    m_frameConfig.shadows.debugCascades = false;
    switch (preset) {
        case ViewPreset::PbrIbl:
            m_frameConfig.debugMode = ForwardPlusDebugMode::Pbr;
            break;
        case ViewPreset::DebugLambert:
            m_frameConfig.debugMode = ForwardPlusDebugMode::DebugLambert;
            break;
        case ViewPreset::ClusterHeatmap:
            m_frameConfig.debugMode = ForwardPlusDebugMode::ClusterHeatmap;
            break;
        case ViewPreset::CsmCascades:
            m_frameConfig.debugMode             = ForwardPlusDebugMode::CsmCascades;
            m_frameConfig.shadows.debugCascades = true;
            break;
        case ViewPreset::MeshletId:
            m_frameConfig.debugMode = ForwardPlusDebugMode::MeshletId;
            break;
        case ViewPreset::LodLevel:
            m_frameConfig.debugMode = ForwardPlusDebugMode::LodLevel;
            break;
    }
}

void EditorApp::LoadProceduralCalibrationScene() noexcept {
    if (m_device) {
        m_device->WaitIdle();
    }
    m_frameConfig.freezeCullingCamera = false;
    m_renderer.InvalidateHiZHistory();

    m_scene          = Scene{};
    m_selectedEntity = kNullEntity;
    m_animatedLights.clear();

    m_sceneMeta.sourceGltf.clear();
    m_sceneMeta.proceduralPreset = "pbr5x5";
    m_sceneMeta.entityPrimitiveKinds.clear();
    m_sceneMeta.materials.clear();
    EnsureBuiltinPrimitiveMetadata();

    auto& reg = m_scene.GetRegistry();

    const ImageData checkerImg  = CreateCheckerboardImage(256U, 256U, 32U);
    const u32       checkerSlot = m_renderer.RegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "FloorChecker");
    MaterialData    floorMat{};
    floorMat.name            = "FloorDielectric";
    floorMat.baseColorFactor = Vec4{0.85f, 0.87f, 0.90f, 1.0f};
    floorMat.metallicFactor  = 0.0f;
    floorMat.roughnessFactor = 0.72f;
    const u32 floorMatId = m_renderer.RegisterMaterial(floorMat, checkerSlot);
    if (floorMatId > 0U) {
        (void)m_renderer.SetMaterialProceduralTexture(floorMatId, ProceduralTextureKind::Checkerboard);
    }

    const Entity floorEnt = m_scene.CreateEntity("FloorPlane");
    reg.emplace<MeshComponent>(floorEnt, MeshComponent{m_primitivePlaneMeshId, floorMatId, m_primitivePlaneBounds, true});
    m_scene.MarkTransformDirty(floorEnt);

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
            const u32 matId   = m_renderer.RegisterMaterial(m);

            const f32 x = (static_cast<f32>(col) - 2.0f) * kStep;
            const f32 z = (static_cast<f32>(row) - 2.0f) * kStep;
            const Entity sphereEnt = m_scene.CreateEntity(m.name.c_str());
            reg.get<TransformComponent>(sphereEnt).local.position = Vec3{x, 0.65f, z};
            reg.emplace<MeshComponent>(sphereEnt, MeshComponent{m_primitiveSphereMeshId, matId, m_primitiveSphereBounds, true});
            m_scene.MarkTransformDirty(sphereEnt);

            if (row == 2U && col == 2U) {
                m_selectedEntity = sphereEnt;
            }
        }
    }

    // 4 HDR emissive posts for Bloom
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
        const u32 matId    = m_renderer.RegisterMaterial(em);

        const Entity postEnt = m_scene.CreateEntity(em.name.c_str());
        auto&        tf      = reg.get<TransformComponent>(postEnt);
        tf.local.position    = postPositions[i];
        tf.local.scale       = Vec3{0.45f, 2.2f, 0.45f};
        reg.emplace<MeshComponent>(postEnt, MeshComponent{m_primitiveCubeMeshId, matId, m_primitiveCubeBounds, true});
        m_scene.MarkTransformDirty(postEnt);
    }

    // Directional Sun
    {
        const Entity sunEnt = m_scene.CreateEntity("SunDirectionalLight");
        reg.get<TransformComponent>(sunEnt).local.rotation =
            MakeRotationFromForward(glm::normalize(Vec3{-0.45f, -0.80f, -0.35f}));
        m_scene.MarkTransformDirty(sunEnt);

        LightComponent sunLight{};
        sunLight.type        = LightType::Directional;
        sunLight.color       = Vec3{1.0f, 0.96f, 0.90f};
        sunLight.intensity   = 3.2f;
        sunLight.castShadows = true;
        sunLight.enabled     = true;
        reg.emplace<LightComponent>(sunEnt, sunLight);
    }

    // Primary MainCamera looking at the 5x5 PBR calibration grid (for Runtime Viewport & Play mode)
    {
        const Entity camEnt = m_scene.CreateEntity("MainCamera");
        const Vec3   camPos{0.0f, 4.5f, 12.5f};
        const Vec3   target{0.0f, 0.7f, 0.0f};
        auto&        camTf = reg.get<TransformComponent>(camEnt);
        camTf.local.position = camPos;
        camTf.local.rotation = MakeRotationFromForward(glm::normalize(target - camPos));
        m_scene.MarkTransformDirty(camEnt);

        CameraComponent camComp{};
        (void)camComp.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, 500.0f);
        camComp.isPrimary = true;
        reg.emplace<CameraComponent>(camEnt, camComp);
    }

    m_sceneBounds = AABB{Vec3{-6.5f, 0.0f, -6.5f}, Vec3{6.5f, 2.5f, 6.5f}};

    // 24 animated local point lights
    const Vec3 sceneCenter = m_sceneBounds.Center();
    const f32  sceneRadius = std::max(glm::length(m_sceneBounds.Size()) * 0.5f, 1.0f);
    const std::array<Vec3, 6> palette{{
        Vec3{1.0f, 0.35f, 0.15f},
        Vec3{0.20f, 0.70f, 1.0f},
        Vec3{0.30f, 1.0f, 0.45f},
        Vec3{1.0f, 0.25f, 0.80f},
        Vec3{1.0f, 0.85f, 0.25f},
        Vec3{0.45f, 0.35f, 1.0f}
    }};

    constexpr u32 kDemoLights = 24U;
    for (u32 i = 0U; i < kDemoLights; ++i) {
        const std::string name = "DemoPointLight_" + std::to_string(i);
        const Entity      ent  = m_scene.CreateEntity(name.c_str());

        const f32 ring   = static_cast<f32>(i % 3U);
        const f32 angle  = (2.0f * kPi * static_cast<f32>(i)) / static_cast<f32>(kDemoLights);
        const f32 orbitR = sceneRadius * 0.55f * (0.45f + 0.32f * ring);
        const f32 baseH  = sceneCenter.y + 0.6f * (1.0f + ring * 0.75f);
        const f32 speed  = ((i % 2U) == 0U ? 1.0f : -1.0f) * (0.35f + 0.12f * ring);
        const f32 bobAmp = 0.4f;

        reg.get<TransformComponent>(ent).local.position = Vec3{
            sceneCenter.x + std::cos(angle) * orbitR,
            baseH,
            sceneCenter.z + std::sin(angle) * orbitR
        };
        m_scene.MarkTransformDirty(ent);

        LightComponent lc{};
        lc.type      = LightType::Point;
        lc.color     = palette[i % palette.size()];
        lc.intensity = 5.5f;
        lc.range     = 8.5f;
        lc.enabled   = true;
        reg.emplace<LightComponent>(ent, lc);

        m_animatedLights.push_back(AnimatedLightRecord{ent, angle, orbitR, baseH, speed, bobAmp});
    }

    m_scene.UpdateWorldTransforms();
    FrameCameraToScene(m_sceneBounds);
    m_statusMessage = "Loaded procedural 5x5 PBR calibration scene.";
}

void EditorApp::LoadIndustrialStressScene() noexcept {
    if (m_device) {
        m_device->WaitIdle();
    }
    m_frameConfig.freezeCullingCamera = false;
    m_renderer.InvalidateHiZHistory();

    m_scene          = Scene{};
    m_selectedEntity = kNullEntity;
    m_animatedLights.clear();

    m_sceneMeta.sourceGltf.clear();
    m_sceneMeta.proceduralPreset = "industrial_stress_2048";
    m_sceneMeta.entityPrimitiveKinds.clear();
    m_sceneMeta.materials.clear();
    EnsureBuiltinPrimitiveMetadata();

    IndustrialStressSceneDesc desc{};
    desc.existingSphereMeshAssetId = m_primitiveSphereMeshId;
    desc.existingCubeMeshAssetId   = m_primitiveCubeMeshId;

    IndustrialStressSceneSummary summary{};
    if (!BuildIndustrialStressScene(m_scene, m_renderer, desc, &summary)) {
        m_statusMessage = "Failed to build Industrial Stress scene.";
        return;
    }

    EnsureBuiltinPrimitiveMetadata();
    SyncSerializedMaterialsMetadata();

    m_sceneBounds = summary.sceneBounds;
    const Vec3 center = m_sceneBounds.Center();
    const auto& reg   = m_scene.GetRegistry();
    const auto  view  = reg.view<const TransformComponent, const LightComponent>();
    u32         idx   = 0U;
    for (const Entity ent : view) {
        const auto& lc = view.get<const LightComponent>(ent);
        if (lc.type != LightType::Point) {
            continue;
        }
        const Vec3 p     = view.get<const TransformComponent>(ent).local.position;
        const Vec3 delta = p - center;
        const f32  r     = std::max(std::sqrt(delta.x * delta.x + delta.z * delta.z), 2.0f);
        const f32  ang   = std::atan2(delta.z, delta.x);
        const f32  speed = ((idx % 2U) == 0U ? 1.0f : -1.0f) * (0.20f + 0.06f * static_cast<f32>(idx % 4U));
        m_animatedLights.push_back(AnimatedLightRecord{ent, ang, r, p.y, speed, 0.45f});
        ++idx;
    }

    // Frame camera to recommended industrial aisle viewpoint
    const f32 aspect    = (m_vpHeight > 0U) ? (static_cast<f32>(m_vpWidth) / static_cast<f32>(m_vpHeight)) : (16.0f / 9.0f);
    const f32 sceneDiag = std::max(glm::length(m_sceneBounds.Size()), 20.0f);
    (void)m_camera.SetPerspective(math::ToRadians(55.0f), aspect, 0.1f, std::max(sceneDiag * 4.0f, 250.0f));
    m_camera.SetPosition(summary.recommendedCameraPos);
    m_camera.LookAt(summary.recommendedCameraTarget);

    m_cameraController.mode             = CameraControlMode::FreeFly;
    m_cameraController.orbitTarget      = summary.recommendedCameraTarget;
    m_cameraController.orbitDistance    = std::max(glm::length(summary.recommendedCameraPos - summary.recommendedCameraTarget), 4.0f);
    m_cameraController.minOrbitDistance = 0.5f;
    m_cameraController.maxOrbitDistance = std::max(sceneDiag * 2.5f, 150.0f);
    m_cameraController.moveSpeed        = 16.0f;
    m_cameraController.zoomSpeed        = 12.0f;

    char msg[128]{};
    std::snprintf(msg,
                  sizeof(msg),
                  "Loaded Industrial Stress (%u spheres, %u occluders, %u meshes).",
                  summary.denseSphereEntities,
                  summary.occluderWallEntities,
                  summary.totalMeshEntities);
    m_statusMessage = msg;
}

bool EditorApp::LoadExternalGltfScene(const std::string& path) noexcept {
    GltfSceneData gltfScene{};
    std::string   err{};
    if (!LoadGltfSceneFromFile(path, gltfScene, &err)) {
        m_statusMessage = "glTF load failed: " + err;
        IX_LOG_WARN("Editor", "Failed to load glTF '%s': %s", path.c_str(), err.c_str());
        return false;
    }

    const u32 meshOffset = m_renderer.GetMeshCount();
    const u32 matOffset  = m_renderer.GetMaterialCount() > 0U ? (m_renderer.GetMaterialCount() - 1U) : 0U;

    const GltfUploadResult upload = m_renderer.UploadGltfSceneAssets(gltfScene);
    if (!upload.success) {
        m_statusMessage = "glTF GPU upload failed for: " + path;
        return false;
    }

    Scene newScene{};
    if (!PopulateSceneFromGltf(gltfScene, newScene)) {
        m_statusMessage = "glTF scene population failed for: " + path;
        return false;
    }

    // Offset 1-based asset IDs if meshes/materials were already registered on this renderer
    if (meshOffset > 0U || matOffset > 0U) {
        auto view = newScene.GetRegistry().view<MeshComponent>();
        for (const Entity e : view) {
            auto& mc = view.get<MeshComponent>(e);
            if (mc.meshAssetId > 0U) {
                mc.meshAssetId += meshOffset;
            }
            if (mc.materialAssetId > 0U) {
                mc.materialAssetId += matOffset;
            }
        }
    }

    // Ensure at least a directional sun light exists
    {
        const Entity sunEnt = newScene.CreateEntity("SunDirectionalLight");
        newScene.GetRegistry().get<TransformComponent>(sunEnt).local.rotation =
            MakeRotationFromForward(glm::normalize(Vec3{-0.45f, -0.80f, -0.35f}));
        newScene.MarkTransformDirty(sunEnt);

        LightComponent sunLight{};
        sunLight.type        = LightType::Directional;
        sunLight.color       = Vec3{1.0f, 0.96f, 0.90f};
        sunLight.intensity   = 3.2f;
        sunLight.castShadows = true;
        sunLight.enabled     = true;
        newScene.GetRegistry().emplace<LightComponent>(sunEnt, sunLight);
    }

    m_sceneBounds = gltfScene.sceneBounds.IsValid()
                        ? gltfScene.sceneBounds
                        : AABB{Vec3{-4.0f, -1.0f, -4.0f}, Vec3{4.0f, 4.0f, 4.0f}};

    // Ensure a primary MainCamera exists for Runtime viewport & Play mode
    if (!HasAnyPrimaryCamera(newScene)) {
        const Vec3 center = m_sceneBounds.Center();
        const f32  radius = std::max(glm::length(m_sceneBounds.Size()) * 0.5f, 1.0f);
        const Vec3 camPos = center + Vec3{0.0f, radius * 0.55f, std::max(radius * 1.85f, 2.5f)};

        const Entity camEnt = newScene.CreateEntity("MainCamera");
        auto&        camTf  = newScene.GetRegistry().get<TransformComponent>(camEnt);
        camTf.local.position = camPos;
        camTf.local.rotation = MakeRotationFromForward(glm::normalize(center - camPos));
        newScene.MarkTransformDirty(camEnt);

        CameraComponent camComp{};
        (void)camComp.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.05f, std::max(radius * 25.0f, 150.0f));
        camComp.isPrimary = true;
        newScene.GetRegistry().emplace<CameraComponent>(camEnt, camComp);
    }

    m_scene          = std::move(newScene);
    m_selectedEntity = kNullEntity;
    m_animatedLights.clear();
    m_sceneMeta.sourceGltf       = path;
    m_sceneMeta.proceduralPreset = "none";
    m_sceneMeta.entityPrimitiveKinds.clear();
    m_sceneMeta.materials.clear();
    EnsureBuiltinPrimitiveMetadata();

    m_scene.UpdateWorldTransforms();
    FrameCameraToScene(m_sceneBounds);
    m_statusMessage = "Loaded glTF scene: " + path;
    return true;
}

bool EditorApp::LoadEnvironmentHdr(const std::string& path) noexcept {
    HdrImageData hdr{};
    std::string  err{};
    if (!LoadHdrImageFromFile(path, hdr, &err)) {
        m_statusMessage = "HDR load failed: " + err;
        IX_LOG_WARN("Editor", "Failed to load HDR '%s': %s", path.c_str(), err.c_str());
        return false;
    }
    if (!m_renderer.SetEnvironmentHdr(hdr)) {
        m_statusMessage = "HDR IBL precompute failed: " + path;
        return false;
    }
    m_sceneMeta.environmentHdr = path;
    m_statusMessage = "Loaded HDR environment: " + path;
    return true;
}

void EditorApp::AddScenePathToProjectManifest(const std::string& path) noexcept {
    if (path.empty()) {
        return;
    }
    const auto it = std::find(m_project.sceneFiles.begin(), m_project.sceneFiles.end(), path);
    if (it == m_project.sceneFiles.end()) {
        m_project.sceneFiles.push_back(path);
    }
    if (m_project.defaultScene.empty()) {
        m_project.defaultScene = path;
    }
}

bool EditorApp::SaveCurrentSceneToFile(const std::string& path) noexcept {
    if (path.empty()) {
        m_statusMessage = "Scene save path is empty.";
        return false;
    }
    EnsureBuiltinPrimitiveMetadata();
    SyncSerializedMaterialsMetadata();
    std::string err{};
    if (!SaveSceneToFile(path, m_scene, &m_sceneMeta, &err)) {
        m_statusMessage = "Save scene failed: " + err;
        return false;
    }
    AddScenePathToProjectManifest(path);
    m_statusMessage = "Saved scene: " + path;
    return true;
}

bool EditorApp::LoadSceneFromIxSceneFile(const std::string& path) noexcept {
    if (path.empty()) {
        m_statusMessage = "Scene load path is empty.";
        return false;
    }
    if (m_playController.IsPlaying()) {
        StopPlaySession();
    }

    Scene                      loadedScene{};
    SceneSerializationMetadata loadedMeta{};
    std::string                err{};
    if (!LoadSceneFromFile(path, loadedScene, &loadedMeta, &err)) {
        m_statusMessage = "Load scene failed: " + err;
        return false;
    }

    // Reconstruct serialized procedural/edited materials when present so Save -> Load preserves full appearance
    std::unordered_map<u32, u32> materialIdRemap{};
    if (loadedMeta.sourceGltf.empty() && !loadedMeta.materials.empty()) {
        std::vector<SerializedMaterialEntry> sortedMats = loadedMeta.materials;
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
            u32 baseSlot = BindlessMaterialRegistry::kDefaultWhiteSlot;
            const bool useChecker = (entry.proceduralTexture == "checkerboard");
            if (useChecker) {
                if (!checkerUploaded) {
                    const ImageData checkerImg = CreateCheckerboardImage(256U, 256U, 32U);
                    const u32 slot = m_renderer.RegisterTexture(checkerImg, RhiFormat::RGBA8_SRGB, "FloorChecker");
                    if (slot != kInvalidBindlessSlot) {
                        checkerSlot = slot;
                    }
                    checkerUploaded = true;
                }
                baseSlot = checkerSlot;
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

            const u32 regId = m_renderer.RegisterMaterial(mat, baseSlot);
            if (regId > 0U) {
                if (useChecker) {
                    (void)m_renderer.SetMaterialProceduralTexture(regId, ProceduralTextureKind::Checkerboard);
                }
                materialIdRemap[entry.materialAssetId] = regId;
            }
        }
    }

    // Rebind primitiveKind fallbacks and sanitize mesh/material IDs against current renderer
    const u32 maxMeshId = m_renderer.GetMeshCount();
    const u32 maxMatId  = m_renderer.GetMaterialCount();
    auto&     reg       = loadedScene.GetRegistry();
    auto      meshView  = reg.view<MeshComponent>();
    for (const Entity e : meshView) {
        auto& mc = meshView.get<MeshComponent>(e);
        const std::string_view kind = loadedMeta.FindEntityPrimitiveKind(e);
        if (mc.meshAssetId == 0U || mc.meshAssetId > maxMeshId) {
            if (kind == "sphere") {
                mc.meshAssetId = m_primitiveSphereMeshId;
                if (!mc.localBounds.IsValid()) mc.localBounds = m_primitiveSphereBounds;
            } else if (kind == "cube") {
                mc.meshAssetId = m_primitiveCubeMeshId;
                if (!mc.localBounds.IsValid()) mc.localBounds = m_primitiveCubeBounds;
            } else if (kind == "plane") {
                mc.meshAssetId = m_primitivePlaneMeshId;
                if (!mc.localBounds.IsValid()) mc.localBounds = m_primitivePlaneBounds;
            }
        }
        if (!materialIdRemap.empty()) {
            if (const auto it = materialIdRemap.find(mc.materialAssetId); it != materialIdRemap.end()) {
                mc.materialAssetId = it->second;
            }
        }
        if (mc.materialAssetId >= maxMatId) {
            mc.materialAssetId = 0U;
        }
    }

    if (!loadedMeta.environmentHdr.empty()) {
        (void)LoadEnvironmentHdr(loadedMeta.environmentHdr);
    }

    m_scene          = std::move(loadedScene);
    m_sceneMeta      = std::move(loadedMeta);
    EnsureBuiltinPrimitiveMetadata();
    m_selectedEntity = kNullEntity;
    m_animatedLights.clear();
    m_scene.UpdateWorldTransforms();

    AddScenePathToProjectManifest(path);
    m_statusMessage = "Loaded scene: " + path;
    return true;
}

void EditorApp::FrameCameraToScene(const AABB& bounds) noexcept {
    const Vec3 center = bounds.IsValid() ? bounds.Center() : Vec3{0.0f, 0.5f, 0.0f};
    const Vec3 size   = bounds.IsValid() ? bounds.Size() : Vec3{10.0f, 4.0f, 10.0f};
    const f32  radius = std::max(glm::length(size) * 0.5f, 1.0f);

    const f32 aspect    = (m_vpHeight > 0U) ? (static_cast<f32>(m_vpWidth) / static_cast<f32>(m_vpHeight)) : (16.0f / 9.0f);
    const f32 nearPlane = std::clamp(radius * 0.005f, 0.02f, 0.5f);
    const f32 farPlane  = std::max(radius * 25.0f, 150.0f);
    (void)m_camera.SetPerspective(math::ToRadians(55.0f), aspect, nearPlane, farPlane);

    m_cameraController.mode             = CameraControlMode::Orbit;
    m_cameraController.orbitTarget      = center;
    m_cameraController.orbitDistance    = std::max(radius * 1.85f, 2.5f);
    m_cameraController.minOrbitDistance = std::max(radius * 0.15f, 0.35f);
    m_cameraController.maxOrbitDistance = std::max(radius * 10.0f, 50.0f);
    m_cameraController.moveSpeed        = std::clamp(radius * 0.85f, 2.5f, 30.0f);
    m_cameraController.zoomSpeed        = std::clamp(radius * 0.9f, 1.5f, 25.0f);

    m_camera.SetPosition(center + Vec3{0.0f, radius * 0.55f, m_cameraController.orbitDistance});
    m_camera.LookAt(center);
}

void EditorApp::UpdateAnimatedLights(f32 elapsedSeconds) noexcept {
    if (!m_animateLights || m_animatedLights.empty() || m_playController.IsPlaying()) {
        return;
    }
    const Vec3 center = m_sceneBounds.IsValid() ? m_sceneBounds.Center() : Vec3{0.0f, 0.5f, 0.0f};
    auto&      reg    = m_scene.GetRegistry();

    for (const AnimatedLightRecord& rec : m_animatedLights) {
        if (!m_scene.IsValid(rec.entity) || !reg.all_of<TransformComponent>(rec.entity)) {
            continue;
        }
        const f32 a  = rec.baseAngle + elapsedSeconds * rec.speed;
        auto&     tf = reg.get<TransformComponent>(rec.entity);
        tf.local.position = Vec3{
            center.x + std::cos(a) * rec.orbitRadius,
            rec.baseHeight + std::sin(elapsedSeconds * 1.7f + rec.baseAngle) * rec.bobAmp,
            center.z + std::sin(a) * rec.orbitRadius
        };
        m_scene.MarkTransformDirty(rec.entity);
    }
}

void EditorApp::UpdateViewportCamera(const InputState& input, f32 dtSeconds) noexcept {
    if (m_viewportMode != ViewportMode::Scene) {
        return;
    }
    if ((!m_viewportHovered && !m_viewportFocused) || ImGui::GetIO().WantTextInput) {
        return;
    }

    CameraControlInput camIn{};
    const bool rmbDown = input.IsMouseButtonDown(MouseButton::Right);
    camIn.lookActive   = rmbDown;
    if (rmbDown) {
        camIn.lookDeltaX = input.GetMouseDeltaX();
        camIn.lookDeltaY = input.GetMouseDeltaY();
    }

    if (m_viewportHovered) {
        camIn.zoomDelta = input.GetMouseScrollY();
    }

    if (rmbDown || m_viewportFocused) {
        if (input.IsKeyDown(KeyCode::W)) camIn.moveForward += 1.0f;
        if (input.IsKeyDown(KeyCode::S)) camIn.moveForward -= 1.0f;
        if (input.IsKeyDown(KeyCode::D)) camIn.moveRight += 1.0f;
        if (input.IsKeyDown(KeyCode::A)) camIn.moveRight -= 1.0f;
        if (input.IsKeyDown(KeyCode::Space)) camIn.moveUp += 1.0f;
        if (input.IsKeyDown(KeyCode::LeftCtrl) || input.IsKeyDown(KeyCode::RightCtrl)) camIn.moveUp -= 1.0f;
        camIn.sprint = input.IsKeyDown(KeyCode::LeftShift) || input.IsKeyDown(KeyCode::RightShift);
    }

    m_cameraController.Update(m_camera, camIn, dtSeconds);
}

void EditorApp::SetPrimaryCameraExclusive(Scene& scene, Entity primaryEntity) noexcept {
    auto& reg  = scene.GetRegistry();
    auto  view = reg.view<CameraComponent>();
    for (const Entity e : view) {
        view.get<CameraComponent>(e).isPrimary = (e == primaryEntity);
    }
}

Entity EditorApp::CreateHierarchyEntity(Scene& scene, Entity parent, HierarchyCreateKind kind) noexcept {
    auto& reg = scene.GetRegistry();
    Entity created = kNullEntity;

    switch (kind) {
        case HierarchyCreateKind::Empty: {
            created = scene.CreateEntity("Empty");
            break;
        }
        case HierarchyCreateKind::Sphere: {
            MaterialData mat{};
            mat.name            = "CustomSphereMat";
            mat.baseColorFactor = Vec4{0.35f, 0.72f, 0.95f, 1.0f};
            mat.metallicFactor  = 0.25f;
            mat.roughnessFactor = 0.35f;
            const u32 matId     = m_renderer.RegisterMaterial(mat);
            created             = scene.CreateEntity("Sphere");
            reg.get<TransformComponent>(created).local.position = Vec3{0.0f, 1.5f, 0.0f};
            reg.emplace<MeshComponent>(created, MeshComponent{m_primitiveSphereMeshId, matId, m_primitiveSphereBounds, true});
            break;
        }
        case HierarchyCreateKind::Cube: {
            MaterialData mat{};
            mat.name            = "CustomCubeMat";
            mat.baseColorFactor = Vec4{0.88f, 0.45f, 0.25f, 1.0f};
            mat.metallicFactor  = 0.1f;
            mat.roughnessFactor = 0.5f;
            const u32 matId     = m_renderer.RegisterMaterial(mat);
            created             = scene.CreateEntity("Cube");
            reg.get<TransformComponent>(created).local.position = Vec3{0.0f, 1.0f, 0.0f};
            reg.emplace<MeshComponent>(created, MeshComponent{m_primitiveCubeMeshId, matId, m_primitiveCubeBounds, true});
            break;
        }
        case HierarchyCreateKind::Plane: {
            MaterialData mat{};
            mat.name            = "CustomPlaneMat";
            mat.baseColorFactor = Vec4{0.68f, 0.72f, 0.76f, 1.0f};
            mat.metallicFactor  = 0.0f;
            mat.roughnessFactor = 0.75f;
            const u32 matId     = m_renderer.RegisterMaterial(mat);
            created             = scene.CreateEntity("Plane");
            auto& tf            = reg.get<TransformComponent>(created);
            tf.local.position   = Vec3{0.0f, 0.05f, 0.0f};
            tf.local.scale      = Vec3{0.25f, 1.0f, 0.25f};
            reg.emplace<MeshComponent>(created, MeshComponent{m_primitivePlaneMeshId, matId, m_primitivePlaneBounds, true});
            break;
        }
        case HierarchyCreateKind::PointLight: {
            created = scene.CreateEntity("PointLight");
            reg.get<TransformComponent>(created).local.position = Vec3{0.0f, 2.5f, 0.0f};
            LightComponent lc{};
            lc.type      = LightType::Point;
            lc.color     = Vec3{1.0f, 0.92f, 0.75f};
            lc.intensity = 6.0f;
            lc.range     = 10.0f;
            lc.enabled   = true;
            reg.emplace<LightComponent>(created, lc);
            break;
        }
        case HierarchyCreateKind::DirectionalLight: {
            created = scene.CreateEntity("DirectionalLight");
            reg.get<TransformComponent>(created).local.rotation =
                MakeRotationFromForward(glm::normalize(Vec3{-0.45f, -0.80f, -0.35f}));
            LightComponent lc{};
            lc.type        = LightType::Directional;
            lc.color       = Vec3{1.0f, 0.96f, 0.90f};
            lc.intensity   = 3.0f;
            lc.castShadows = true;
            lc.enabled     = true;
            reg.emplace<LightComponent>(created, lc);
            break;
        }
        case HierarchyCreateKind::MainCamera: {
            created = scene.CreateEntity("MainCamera");
            const Vec3 camPos{0.0f, 4.0f, 10.0f};
            auto&      tf = reg.get<TransformComponent>(created);
            tf.local.position = (parent == kNullEntity) ? camPos : Vec3{0.0f, 0.0f, 0.0f};
            if (parent == kNullEntity) {
                tf.local.rotation = MakeRotationFromForward(glm::normalize(Vec3{0.0f, 0.5f, 0.0f} - camPos));
            }
            CameraComponent cc{};
            (void)cc.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, 500.0f);
            cc.isPrimary = false;
            reg.emplace<CameraComponent>(created, cc);
            SetPrimaryCameraExclusive(scene, created);
            break;
        }
        case HierarchyCreateKind::None:
            return kNullEntity;
    }

    if (created != kNullEntity) {
        if (parent != kNullEntity && scene.IsValid(parent)) {
            (void)scene.SetParent(created, parent);
        }
        scene.MarkTransformDirty(created);
        scene.UpdateWorldTransforms();
        m_selectedEntity = created;
    }
    return created;
}

Entity EditorApp::DuplicateEntity(Scene& scene, Entity source) noexcept {
    if (!scene.IsValid(source)) {
        return kNullEntity;
    }
    auto& reg = scene.GetRegistry();

    std::string dupName = "Entity_Copy";
    if (const auto* tag = reg.try_get<TagComponent>(source)) {
        dupName = std::string(tag->name) + "_Copy";
    }

    const Entity dup = scene.CreateEntity(dupName.c_str());

    // Copy components safely (fetch source pointers after CreateEntity in case storage reallocated)
    const auto srcTr = reg.get<TransformComponent>(source);
    auto&      dstTr = reg.get<TransformComponent>(dup);
    dstTr.local            = srcTr.local;
    dstTr.local.position.x += 0.5f;
    dstTr.dirty            = true;

    if (const auto* srcMesh = reg.try_get<MeshComponent>(source)) {
        const MeshComponent copyMesh = *srcMesh;
        reg.emplace<MeshComponent>(dup, copyMesh);
    }
    if (const auto* srcLight = reg.try_get<LightComponent>(source)) {
        const LightComponent copyLight = *srcLight;
        reg.emplace<LightComponent>(dup, copyLight);
    }
    if (const auto* srcCam = reg.try_get<CameraComponent>(source)) {
        CameraComponent copyCam = *srcCam;
        copyCam.isPrimary       = false; // Preserve single primary camera invariant
        reg.emplace<CameraComponent>(dup, copyCam);
    }

    const Entity parent = reg.get<RelationshipComponent>(source).parent;
    if (parent != kNullEntity && scene.IsValid(parent)) {
        (void)scene.SetParent(dup, parent);
    }

    scene.MarkTransformDirty(dup);
    scene.UpdateWorldTransforms();
    m_selectedEntity = dup;
    return dup;
}

bool EditorApp::MatchesHierarchyFilter(const Scene& scene, Entity entity) const noexcept {
    if (!scene.IsValid(entity)) {
        return false;
    }
    if (m_hierarchyFilter[0] == '\0') {
        return true;
    }
    const auto& reg = scene.GetRegistry();
    if (const auto* tag = reg.try_get<TagComponent>(entity)) {
        if (ContainsCaseInsensitive(tag->name, m_hierarchyFilter)) {
            return true;
        }
    }
    if (const auto* rel = reg.try_get<RelationshipComponent>(entity)) {
        Entity child = rel->firstChild;
        while (child != kNullEntity && scene.IsValid(child)) {
            if (MatchesHierarchyFilter(scene, child)) {
                return true;
            }
            child = reg.get<RelationshipComponent>(child).nextSibling;
        }
    }
    return false;
}

void EditorApp::StartPlaySession() noexcept {
    if (m_playController.IsPlaying()) {
        return;
    }

    EnsureBuiltinPrimitiveMetadata();
    SyncSerializedMaterialsMetadata();
    std::string err{};
    if (!m_playController.StartInMemoryPlay(m_scene, m_sceneMeta, &err)) {
        m_statusMessage = "Play failed: " + err;
        return;
    }

    std::error_code ec;
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path(ec);
    m_playSnapshotPath = (ec ? std::filesystem::path(".") : tempDir) / "ixion_play_snapshot.ixscene";

    if (!m_playController.WritePlaySnapshotFile(m_playSnapshotPath, m_scene, m_sceneMeta, &err)) {
        IX_LOG_WARN("Editor", "Failed to write Play snapshot '%s': %s",
                    m_playSnapshotPath.string().c_str(), err.c_str());
        (void)m_playController.StopInMemoryPlay(m_scene, &m_sceneMeta);
        m_statusMessage = "Play snapshot write failed: " + err;
        return;
    }

    const std::filesystem::path runtimeExe(IXION_RUNTIME_EXECUTABLE_PATH);
    std::vector<std::string> launchArgs{
        "--scene=" + m_playSnapshotPath.string(),
        "--play-session"
    };
    switch (m_frameConfig.geometryPath) {
        case GeometryPipelinePath::PrimaryVertexGpuDriven:
            launchArgs.emplace_back("--gpu-driven");
            break;
        case GeometryPipelinePath::OpportunisticMeshShaderIndirect:
            launchArgs.emplace_back("--mesh-shader-indirect");
            break;
        case GeometryPipelinePath::OpportunisticMeshShader:
            launchArgs.emplace_back("--mesh-shader");
            break;
        case GeometryPipelinePath::PrimaryVertex:
            launchArgs.emplace_back("--primary-vertex");
            break;
        case GeometryPipelinePath::Auto:
            break;
    }
    if (m_frameConfig.enableHiZCulling) {
        launchArgs.emplace_back("--hiz");
    }
    if (!m_frameConfig.enableTwoPhaseHiZ) {
        launchArgs.emplace_back("--no-two-phase");
    }
    if (m_frameConfig.forceIndirectFallback) {
        launchArgs.emplace_back("--indirect-fallback");
    }

    m_playProcessLaunched = m_playProcess.Launch(runtimeExe, launchArgs);
    if (!m_playProcessLaunched) {
        IX_LOG_WARN("Editor", "Could not launch IxionRuntime at '%s'; running in-editor ephemeral Play preview.",
                    runtimeExe.string().c_str());
        m_statusMessage = "PLAY MODE (Ephemeral - in-editor preview; Runtime exe unavailable)";
    } else {
        m_statusMessage = "PLAY MODE (Ephemeral - separate Runtime window active)";
    }

    m_selectedEntity = kNullEntity;
    m_viewportMode   = ViewportMode::Runtime;
}

void EditorApp::StopPlaySession() noexcept {
    if (!m_playController.IsPlaying()) {
        return;
    }

    if (m_playProcessLaunched || m_playProcess.IsRunning()) {
        (void)m_playProcess.Terminate();
    }
    m_playProcessLaunched = false;

    if (!m_playSnapshotPath.empty()) {
        std::error_code ec;
        std::filesystem::remove(m_playSnapshotPath, ec);
        m_playSnapshotPath.clear();
    }

    std::string err{};
    if (!m_playController.StopInMemoryPlay(m_scene, &m_sceneMeta, &err)) {
        IX_LOG_WARN("Editor", "Failed to restore editing scene from Play snapshot: %s", err.c_str());
    }
    EnsureBuiltinPrimitiveMetadata();

    // Clear stale entity handles from m_animatedLights (entities were recreated from snapshot)
    m_animatedLights.clear();
    m_selectedEntity = kNullEntity;
    m_viewportMode   = ViewportMode::Scene;
    m_statusMessage  = "Stopped Play session; editing scene restored from snapshot.";
}

void EditorApp::BuildDefaultDockLayout(u32 dockspaceId) noexcept {
    const ImGuiID rootId = static_cast<ImGuiID>(dockspaceId);
    ImGui::DockBuilderRemoveNode(rootId);
    ImGui::DockBuilderAddNode(rootId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(rootId, ImGui::GetMainViewport()->WorkSize);

    ImGuiID dockMain   = rootId;
    ImGuiID dockLeft   = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left,  0.20f,          nullptr, &dockMain);
    ImGuiID dockRight  = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.24f / 0.80f,  nullptr, &dockMain);
    ImGuiID dockBottom = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down,  0.26f,          nullptr, &dockMain);

    ImGui::DockBuilderDockWindow("Scene Hierarchy", dockLeft);
    ImGui::DockBuilderDockWindow("Inspector",       dockRight);
    ImGui::DockBuilderDockWindow("Viewport 3D",     dockMain);
    ImGui::DockBuilderDockWindow("GPU Profiler",    dockBottom);
    ImGui::DockBuilderDockWindow("Module Manager",  dockBottom);
    ImGui::DockBuilderFinish(rootId);
}

void EditorApp::DrawMainMenuBar() noexcept {
    const bool isPlaying = m_playController.IsPlaying();
    if (isPlaying) {
        ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0.11f, 0.30f, 0.16f, 1.0f));
    }

    const bool openBar = ImGui::BeginMainMenuBar();
    if (isPlaying) {
        ImGui::PopStyleColor();
    }
    if (!openBar) {
        return;
    }

    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Project (Wizard)...")) {
            m_openProjectWizardPopup = true;
        }
        if (ImGui::MenuItem("Open Project (.ixproj)...")) {
            m_openProjectPathPopup = true;
        }
        if (ImGui::MenuItem("Save Project", nullptr, false, !m_projectFilePath.empty())) {
            std::string err{};
            if (SaveProjectManifest(m_projectFilePath, m_project, &err)) {
                m_statusMessage = "Saved project: " + m_projectFilePath.string();
            } else {
                m_statusMessage = "Save failed: " + err;
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save Scene (.ixscene)...", nullptr, false, !isPlaying)) {
            m_openSaveScenePopup = true;
        }
        if (ImGui::MenuItem("Load Scene (.ixscene)...", nullptr, false, !isPlaying)) {
            m_openLoadScenePopup = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Export Project...", nullptr, false, !isPlaying)) {
            PrepareDefaultExportOutputDir();
            m_openExportModal = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Load glTF / GLB Scene...", nullptr, false, !isPlaying)) {
            m_openGltfPopup = true;
        }
        if (ImGui::MenuItem("Load HDR Environment...")) {
            m_openHdrPopup = true;
        }
        if (ImGui::MenuItem("Reset Procedural PBR Scene", nullptr, false, !isPlaying)) {
            LoadProceduralCalibrationScene();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Exit")) {
            m_window->RequestClose();
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Scene")) {
        if (ImGui::MenuItem("Load Industrial Stress (2,048+)", nullptr, false, !isPlaying)) {
            LoadIndustrialStressScene();
        }
        if (ImGui::MenuItem("Reset Default 5x5 Scene", nullptr, false, !isPlaying)) {
            LoadProceduralCalibrationScene();
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Viewport 3D", nullptr, &m_showViewport);
        ImGui::MenuItem("Scene Hierarchy", nullptr, &m_showHierarchy);
        ImGui::MenuItem("Inspector", nullptr, &m_showInspector);
        ImGui::MenuItem("Module Manager", nullptr, &m_showModules);
        ImGui::MenuItem("GPU Profiler", nullptr, &m_showProfiler);
        ImGui::Separator();
        if (ImGui::MenuItem("Reset Layout")) {
            m_showViewport           = true;
            m_showHierarchy          = true;
            m_showInspector          = true;
            m_showModules            = true;
            m_showProfiler           = true;
            m_requestResetDockLayout = true;
        }
        ImGui::Separator();
        ImGui::MenuItem("ImGui Demo Window", nullptr, &m_showDemoWindow);
        ImGui::EndMenu();
    }

    ImGui::Separator();

    // Play / Stop controls (ADR-013)
    if (isPlaying) {
        ImGui::BeginDisabled();
    }
    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.16f, 0.56f, 0.24f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.68f, 0.30f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.12f, 0.45f, 0.19f, 1.0f));
    if (ImGui::SmallButton("Play")) {
        StartPlaySession();
    }
    ImGui::PopStyleColor(3);
    if (isPlaying) {
        ImGui::EndDisabled();
    }

    ImGui::SameLine();
    if (!isPlaying) {
        ImGui::BeginDisabled();
    }
    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.68f, 0.18f, 0.18f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.82f, 0.24f, 0.24f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.55f, 0.14f, 0.14f, 1.0f));
    if (ImGui::SmallButton("Stop")) {
        StopPlaySession();
    }
    ImGui::PopStyleColor(3);
    if (!isPlaying) {
        ImGui::EndDisabled();
    }

    ImGui::SameLine();
    if (isPlaying) {
        ImGui::BeginDisabled();
    }
    if (ImGui::SmallButton("Export")) {
        PrepareDefaultExportOutputDir();
        m_openExportModal = true;
    }
    if (isPlaying) {
        ImGui::EndDisabled();
    }

    ImGui::Separator();
    if (m_playController.IsPlaying()) {
        ImGui::TextColored(ImVec4(0.55f, 1.0f, 0.60f, 1.0f),
                           "PLAY MODE (Ephemeral - separate Runtime window active)");
    } else {
        ImGui::TextDisabled("Project: %s (%s) | Tier: %s | %s",
                            m_project.name.c_str(),
                            ToString(m_project.templateType),
                            ToString(m_tierPolicy.tier),
                            m_statusMessage.c_str());
    }

    ImGui::EndMainMenuBar();
}

void EditorApp::DrawViewportPanel(u32 activeFrameSlot) noexcept {
    if (!m_showViewport) {
        m_viewportHovered = false;
        m_viewportFocused = false;
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(960.0f, 600.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Viewport 3D", &m_showViewport)) {
        // Dual Viewport Mode selector: [ Scene ] [ Runtime ]
        const bool isSceneMode = (m_viewportMode == ViewportMode::Scene);
        if (isSceneMode) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.46f, 0.78f, 1.0f));
        }
        if (ImGui::Button("Scene")) {
            m_viewportMode = ViewportMode::Scene;
        }
        if (isSceneMode) {
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();

        if (!isSceneMode) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.58f, 0.30f, 1.0f));
        }
        if (ImGui::Button("Runtime")) {
            m_viewportMode = ViewportMode::Runtime;
        }
        if (!isSceneMode) {
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();

        if (m_viewportMode == ViewportMode::Scene) {
            const bool isOrbit = (m_cameraController.mode == CameraControlMode::Orbit);
            if (ImGui::Button(isOrbit ? "Cam: Orbit" : "Cam: FreeFly")) {
                m_cameraController.mode = isOrbit ? CameraControlMode::FreeFly : CameraControlMode::Orbit;
            }
            ImGui::SameLine();

            const char* viewNames[] = {
                "PBR+IBL", "Lambert", "ClusterHeatmap", "CsmCascades", "Meshlet ID", "LOD Level"
            };
            int viewIdx = static_cast<int>(m_viewPreset);
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::Combo("##ViewPreset", &viewIdx, viewNames, 6)) {
                ApplyViewPreset(static_cast<ViewPreset>(viewIdx));
            }
            ImGui::SameLine();

            if (ImGui::Button("LOD/Meshlets")) {
                ImGui::OpenPopup("LodMeshletsPopover");
            }
            if (ImGui::BeginPopup("LodMeshletsPopover")) {
                const char* geoPathLabels[] = {
                    "Auto",
                    "Primary (CPU)",
                    "Primary (GPU-Driven)",
                    "Mesh Shader (Direct)",
                    "Mesh Shader (Indirect)"
                };
                constexpr std::array<GeometryPipelinePath, 5> kComboToPath{{
                    GeometryPipelinePath::Auto,
                    GeometryPipelinePath::PrimaryVertex,
                    GeometryPipelinePath::PrimaryVertexGpuDriven,
                    GeometryPipelinePath::OpportunisticMeshShader,
                    GeometryPipelinePath::OpportunisticMeshShaderIndirect
                }};
                int geoPathIdx = 0;
                for (int i = 0; i < 5; ++i) {
                    if (kComboToPath[static_cast<usize>(i)] == m_frameConfig.geometryPath) {
                        geoPathIdx = i;
                        break;
                    }
                }
                ImGui::SetNextItemWidth(190.0f);
                if (ImGui::Combo("Geometry Path", &geoPathIdx, geoPathLabels, 5)) {
                    m_frameConfig.geometryPath = kComboToPath[static_cast<usize>(std::clamp(geoPathIdx, 0, 4))];
                }

                if (m_renderer.SupportsGpuDrivenPath()) {
                    const bool indirectCountActive =
                        m_device &&
                        m_device->GetGpuCapabilities().supportsDrawIndirectCount &&
                        !m_frameConfig.forceIndirectFallback;
                    ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f),
                                       "GPU-Driven: ON (%s)",
                                       indirectCountActive ? "IndirectCount" : "Fallback");
                } else {
                    ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.35f, 1.0f),
                                       "GPU-Driven: Unavailable");
                }

                if (m_renderer.SupportsMeshShaderPath()) {
                    ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f),
                                       "Mesh Shaders: Supported (%s%s)",
                                       ToString(m_tierPolicy.tier),
                                       m_renderer.SupportsIndirectMeshShaderPath() ? ", Indirect OK" : "");
                } else {
                    ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.35f, 1.0f),
                                       "Mesh Shaders: Unavailable");
                }
                ImGui::Separator();

                const bool supportsHiZ = m_renderer.SupportsHiZCulling();
                if (!supportsHiZ) {
                    ImGui::BeginDisabled();
                }
                ImGui::Checkbox("Hi-Z Occlusion", &m_frameConfig.enableHiZCulling);
                if (!m_frameConfig.enableHiZCulling) {
                    ImGui::BeginDisabled();
                }
                ImGui::Checkbox("Two-Phase Hi-Z", &m_frameConfig.enableTwoPhaseHiZ);
                if (!m_frameConfig.enableHiZCulling) {
                    ImGui::EndDisabled();
                }
                if (!supportsHiZ) {
                    ImGui::EndDisabled();
                }
                ImGui::Checkbox("Freeze Culling Camera", &m_frameConfig.freezeCullingCamera);
                ImGui::Checkbox("Force Indirect Fallback", &m_frameConfig.forceIndirectFallback);
                ImGui::Separator();

                const char* lodLabels[] = {"Auto", "LOD 0", "LOD 1", "LOD 2", "LOD 3"};
                int         lodChoice   = (m_frameConfig.forcedLod < 0)
                                              ? 0
                                              : std::clamp(m_frameConfig.forcedLod + 1, 1, 4);
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::Combo("LOD", &lodChoice, lodLabels, 5)) {
                    m_frameConfig.forcedLod = (lodChoice == 0) ? -1 : (lodChoice - 1);
                }
                ImGui::Checkbox("Meshlet Cull", &m_frameConfig.enableMeshletCulling);
                ImGui::SetNextItemWidth(140.0f);
                ImGui::SliderFloat("LOD Error (px)", &m_frameConfig.lodMaxPixelError, 0.25f, 8.0f, "%.2f");
                ImGui::EndPopup();
            }
            ImGui::SameLine();

            const bool supportsWire = m_renderer.SupportsWireframe();
            if (!supportsWire) {
                ImGui::BeginDisabled();
            }
            if (ImGui::Button(m_frameConfig.wireframe ? "Mode: Wireframe" : "Mode: Fill")) {
                m_frameConfig.wireframe = !m_frameConfig.wireframe;
            }
            if (!supportsWire) {
                ImGui::EndDisabled();
            }
            ImGui::SameLine();

            const bool csmAllowed   = HasFlag(m_project.enabledModules, ProjectModuleFlags::CsmShadows);
            const bool bloomAllowed = HasFlag(m_project.enabledModules, ProjectModuleFlags::BloomHdr);
            const bool iblAllowed   = HasFlag(m_project.enabledModules, ProjectModuleFlags::IblEnvironment);

            if (!csmAllowed) ImGui::BeginDisabled();
            ImGui::Checkbox("CSM", &m_frameConfig.shadows.enabled);
            if (!csmAllowed) ImGui::EndDisabled();
            ImGui::SameLine();

            if (!bloomAllowed) ImGui::BeginDisabled();
            ImGui::Checkbox("Bloom", &m_frameConfig.postProcess.bloomEnabled);
            if (!bloomAllowed) ImGui::EndDisabled();
            ImGui::SameLine();

            if (!iblAllowed) ImGui::BeginDisabled();
            ImGui::Checkbox("IBL", &m_frameConfig.enableIbl);
            if (!iblAllowed) ImGui::EndDisabled();
            ImGui::SameLine();

            ImGui::Checkbox("Z-Prepass", &m_frameConfig.enableDepthPrepass);
            ImGui::SameLine();

            if (ImGui::Button("Reset Cam")) {
                FrameCameraToScene(m_sceneBounds);
            }
            if (m_frameConfig.freezeCullingCamera) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.14f, 1.0f), "[CULL FROZEN]");
            }
        } else {
            ImGui::TextDisabled("Runtime Preview (Main Camera - PBR+IBL)");
        }

        ImGui::Separator();

        const ImVec2 avail  = ImGui::GetContentRegionAvail();
        const u32    availW = (avail.x >= 64.0f) ? static_cast<u32>(avail.x) : 64U;
        const u32    availH = (avail.y >= 64.0f) ? static_cast<u32>(avail.y) : 64U;

        // Defer actual GPU target recreation to next frame start (after WaitIdle) when not dragging splitters
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
            (availW != m_vpWidth || availH != m_vpHeight)) {
            m_desiredVpWidth  = availW;
            m_desiredVpHeight = availH;
        }

        const bool render3dEnabled = HasFlag(m_project.enabledModules, ProjectModuleFlags::Render3D);
        if (!render3dEnabled) {
            m_viewportHovered = false;
            m_viewportFocused = false;
            ImGui::Spacing();
            ImGui::TextWrapped("Render3D module is disabled in ProjectManifest. Re-enable Render3D in the Module Manager panel to resume 3D viewport rendering.");
        } else if (m_viewportMode == ViewportMode::Runtime && !m_runtimeCameraValid) {
            // Solid black viewport with centered white warning text when no primary camera is active
            m_viewportHovered = false;
            m_viewportFocused = false;

            const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
            const ImVec2 canvasSize(static_cast<f32>(availW), static_cast<f32>(availH));
            const ImVec2 canvasMax(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(canvasMin, canvasMax, IM_COL32(0, 0, 0, 255));

            const char* titleText = "No Main Camera in Scene";
            const char* subText   = "Right-click Hierarchy -> Camera -> Main Camera (or enable 'Is Primary')";
            const ImVec2 titleSz  = ImGui::CalcTextSize(titleText);
            const ImVec2 subSz    = ImGui::CalcTextSize(subText);

            const f32 centerX = canvasMin.x + canvasSize.x * 0.5f;
            const f32 centerY = canvasMin.y + canvasSize.y * 0.5f;

            drawList->AddText(ImVec2(centerX - titleSz.x * 0.5f, centerY - titleSz.y - 4.0f),
                              IM_COL32(255, 255, 255, 255),
                              titleText);
            drawList->AddText(ImVec2(centerX - subSz.x * 0.5f, centerY + 6.0f),
                              IM_COL32(190, 195, 205, 255),
                              subText);

            ImGui::Dummy(canvasSize);
        } else if (m_viewportTexIds[activeFrameSlot] != 0ULL) {
            ImGui::Image(
                ImTextureRef(static_cast<ImTextureID>(m_viewportTexIds[activeFrameSlot])),
                ImVec2(static_cast<f32>(availW), static_cast<f32>(availH)));
            m_viewportHovered = ImGui::IsItemHovered();
            m_viewportFocused = ImGui::IsWindowFocused();

            // Left-click CPU ray-picking in Scene mode
            const ImVec2 vpMin  = ImGui::GetItemRectMin();
            const ImVec2 vpMax  = ImGui::GetItemRectMax();
            const ImVec2 vpSize(vpMax.x - vpMin.x, vpMax.y - vpMin.y);

            if (m_viewportMode == ViewportMode::Scene) {
                if (m_viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    const ImVec2 mp   = ImGui::GetIO().MousePos;
                    m_vpLeftPressX     = mp.x;
                    m_vpLeftPressY     = mp.y;
                    m_vpLeftPressValid = true;
                }

                if (m_vpLeftPressValid && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    const ImVec2 mp    = ImGui::GetIO().MousePos;
                    const f32    dx    = mp.x - m_vpLeftPressX;
                    const f32    dy    = mp.y - m_vpLeftPressY;
                    const f32    drag  = std::sqrt(dx * dx + dy * dy);
                    const bool   inBox = (mp.x >= vpMin.x && mp.x <= vpMax.x &&
                                          mp.y >= vpMin.y && mp.y <= vpMax.y);

                    if (drag < 4.0f && inBox && !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
                        vpSize.x > 1.0f && vpSize.y > 1.0f) {
                        const f32 u = std::clamp((mp.x - vpMin.x) / vpSize.x, 0.0f, 1.0f);
                        const f32 v = std::clamp((mp.y - vpMin.y) / vpSize.y, 0.0f, 1.0f);
                        const Ray pickRay = ComputeViewportPickRay(m_camera, u, v);
                        const RayPickResult res = PickEntityByRay(GetActiveScene(), pickRay);
                        m_selectedEntity = res.hit ? res.entity : kNullEntity;
                    }
                    m_vpLeftPressValid = false;
                }
            } else {
                m_vpLeftPressValid = false;
            }
        } else {
            m_viewportHovered = false;
            m_viewportFocused = false;
        }
    } else {
        m_viewportHovered = false;
        m_viewportFocused = false;
    }
    ImGui::End();
}

void EditorApp::DrawHierarchyNode(Scene& scene, Entity entity) noexcept {
    if (!scene.IsValid(entity) || !MatchesHierarchyFilter(scene, entity)) {
        return;
    }

    const auto& reg = scene.GetRegistry();
    const char* name = "Entity";
    if (const auto* tag = reg.try_get<TagComponent>(entity); tag != nullptr && tag->name[0] != '\0') {
        name = tag->name;
    }

    const auto* rel = reg.try_get<RelationshipComponent>(entity);
    const bool  hasChildren = (rel != nullptr && rel->firstChild != kNullEntity);

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (!hasChildren) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (entity == m_selectedEntity) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    const u32  rawId  = static_cast<u32>(entt::to_integral(entity));
    const bool opened = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<usize>(rawId) + 1ULL),
                                          flags,
                                          "%s",
                                          name);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        m_selectedEntity = entity;
    }

    // Per-entity right-click context menu (auto-selects clicked entity)
    if (ImGui::BeginPopupContextItem()) {
        m_selectedEntity = entity;

        if (ImGui::BeginMenu("Create Child")) {
            if (ImGui::MenuItem("Empty")) {
                m_pendingCreateParent = entity;
                m_pendingCreateKind   = HierarchyCreateKind::Empty;
            }
            if (ImGui::MenuItem("Sphere")) {
                m_pendingCreateParent = entity;
                m_pendingCreateKind   = HierarchyCreateKind::Sphere;
            }
            if (ImGui::MenuItem("Cube")) {
                m_pendingCreateParent = entity;
                m_pendingCreateKind   = HierarchyCreateKind::Cube;
            }
            if (ImGui::MenuItem("Plane")) {
                m_pendingCreateParent = entity;
                m_pendingCreateKind   = HierarchyCreateKind::Plane;
            }
            if (ImGui::MenuItem("Point Light")) {
                m_pendingCreateParent = entity;
                m_pendingCreateKind   = HierarchyCreateKind::PointLight;
            }
            if (ImGui::MenuItem("Camera")) {
                m_pendingCreateParent = entity;
                m_pendingCreateKind   = HierarchyCreateKind::MainCamera;
            }
            ImGui::EndMenu();
        }

        if (ImGui::MenuItem("Duplicate")) {
            m_pendingDuplicateEntity = entity;
        }

        const bool hasParent = (rel != nullptr && rel->parent != kNullEntity);
        if (ImGui::MenuItem("Detach from Parent", nullptr, false, hasParent)) {
            m_pendingDetachEntity = entity;
        }

        ImGui::Separator();
        if (ImGui::MenuItem("Delete")) {
            m_pendingDeleteEntity = entity;
        }
        ImGui::EndPopup();
    }

    if (hasChildren && opened) {
        Entity child = rel->firstChild;
        while (child != kNullEntity && scene.IsValid(child)) {
            const Entity next = reg.get<RelationshipComponent>(child).nextSibling;
            DrawHierarchyNode(scene, child);
            child = next;
        }
        ImGui::TreePop();
    }
}

void EditorApp::DrawHierarchyPanel() noexcept {
    if (!m_showHierarchy) {
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(280.0f, 540.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Scene Hierarchy", &m_showHierarchy)) {
        Scene& activeScene = GetActiveScene();

        // Clean header: search filter + entity count
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##HierarchyFilter", "Search entities...", m_hierarchyFilter, sizeof(m_hierarchyFilter));
        ImGui::TextDisabled("Entities: %zu (Right-click for actions)", activeScene.GetEntityCount());
        ImGui::Separator();

        // Reset deferred action slots before traversal
        m_pendingCreateParent    = kNullEntity;
        m_pendingCreateKind      = HierarchyCreateKind::None;
        m_pendingDuplicateEntity = kNullEntity;
        m_pendingDetachEntity    = kNullEntity;
        m_pendingDeleteEntity    = kNullEntity;

        // Render root entities recursively
        const auto& reg     = activeScene.GetRegistry();
        const auto  relView = reg.view<const RelationshipComponent>();
        std::vector<Entity> roots{};
        for (const Entity e : relView) {
            if (relView.get<const RelationshipComponent>(e).parent == kNullEntity) {
                roots.push_back(e);
            }
        }
        std::reverse(roots.begin(), roots.end());
        for (const Entity root : roots) {
            DrawHierarchyNode(activeScene, root);
        }

        // Empty-area right-click context menu
        if (ImGui::BeginPopupContextWindow("HierarchyBgContext",
                                           ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
            if (ImGui::MenuItem("Create Empty")) {
                m_pendingCreateParent = kNullEntity;
                m_pendingCreateKind   = HierarchyCreateKind::Empty;
            }
            if (ImGui::BeginMenu("3D Object")) {
                if (ImGui::MenuItem("Sphere")) {
                    m_pendingCreateParent = kNullEntity;
                    m_pendingCreateKind   = HierarchyCreateKind::Sphere;
                }
                if (ImGui::MenuItem("Cube")) {
                    m_pendingCreateParent = kNullEntity;
                    m_pendingCreateKind   = HierarchyCreateKind::Cube;
                }
                if (ImGui::MenuItem("Plane")) {
                    m_pendingCreateParent = kNullEntity;
                    m_pendingCreateKind   = HierarchyCreateKind::Plane;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Light")) {
                if (ImGui::MenuItem("Point Light")) {
                    m_pendingCreateParent = kNullEntity;
                    m_pendingCreateKind   = HierarchyCreateKind::PointLight;
                }
                if (ImGui::MenuItem("Directional Light")) {
                    m_pendingCreateParent = kNullEntity;
                    m_pendingCreateKind   = HierarchyCreateKind::DirectionalLight;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Camera")) {
                if (ImGui::MenuItem("Main Camera")) {
                    m_pendingCreateParent = kNullEntity;
                    m_pendingCreateKind   = HierarchyCreateKind::MainCamera;
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }

        // Apply deferred context-menu mutations safely outside tree traversal
        if (m_pendingCreateKind != HierarchyCreateKind::None) {
            (void)CreateHierarchyEntity(activeScene, m_pendingCreateParent, m_pendingCreateKind);
        } else if (m_pendingDuplicateEntity != kNullEntity) {
            (void)DuplicateEntity(activeScene, m_pendingDuplicateEntity);
        } else if (m_pendingDetachEntity != kNullEntity) {
            activeScene.DetachFromParent(m_pendingDetachEntity);
            activeScene.UpdateWorldTransforms();
        } else if (m_pendingDeleteEntity != kNullEntity) {
            if (m_selectedEntity == m_pendingDeleteEntity ||
                activeScene.IsDescendantOf(m_selectedEntity, m_pendingDeleteEntity)) {
                m_selectedEntity = kNullEntity;
            }
            activeScene.DestroyEntity(m_pendingDeleteEntity);
            activeScene.UpdateWorldTransforms();
        }
    }
    ImGui::End();
}

void EditorApp::DrawInspectorPanel() noexcept {
    if (!m_showInspector) {
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(340.0f, 600.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Inspector", &m_showInspector)) {
        Scene& activeScene = GetActiveScene();
        if (!activeScene.IsValid(m_selectedEntity)) {
            ImGui::TextDisabled("Select an entity in Scene Hierarchy or click in Viewport.");
            ImGui::End();
            return;
        }

        auto& reg = activeScene.GetRegistry();

        // 1. TagComponent
        if (auto* tag = reg.try_get<TagComponent>(m_selectedEntity)) {
            char nameBuf[TagComponent::kMaxNameLength]{};
            std::snprintf(nameBuf, sizeof(nameBuf), "%s", tag->name);
            if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) {
                tag->SetName(nameBuf);
            }
        }

        // 2. TransformComponent
        if (auto* tf = reg.try_get<TransformComponent>(m_selectedEntity)) {
            if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
                bool changed = false;
                f32  pos[3]  = {tf->local.position.x, tf->local.position.y, tf->local.position.z};
                if (ImGui::DragFloat3("Position", pos, 0.05f)) {
                    tf->local.position = Vec3{pos[0], pos[1], pos[2]};
                    changed            = true;
                }

                const Vec3 eulerRad = tf->local.GetEulerRadians();
                f32        eulerDeg[3] = {
                    math::ToDegrees(eulerRad.x),
                    math::ToDegrees(eulerRad.y),
                    math::ToDegrees(eulerRad.z)
                };
                if (ImGui::DragFloat3("Rotation (deg)", eulerDeg, 0.5f)) {
                    tf->local.SetEulerRadians(Vec3{
                        math::ToRadians(eulerDeg[0]),
                        math::ToRadians(eulerDeg[1]),
                        math::ToRadians(eulerDeg[2])
                    });
                    changed = true;
                }

                f32 scl[3] = {tf->local.scale.x, tf->local.scale.y, tf->local.scale.z};
                if (ImGui::DragFloat3("Scale", scl, 0.02f, 0.01f, 100.0f)) {
                    tf->local.scale = Vec3{scl[0], scl[1], scl[2]};
                    changed         = true;
                }

                if (changed) {
                    activeScene.MarkTransformDirty(m_selectedEntity);
                }
            }
        }

        // 3. CameraComponent
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (auto* cc = reg.try_get<CameraComponent>(m_selectedEntity)) {
                bool isPrimary = cc->isPrimary;
                if (ImGui::Checkbox("Is Primary", &isPrimary)) {
                    if (isPrimary) {
                        SetPrimaryCameraExclusive(activeScene, m_selectedEntity);
                    } else {
                        cc->isPrimary = false;
                    }
                }

                const char* projNames[] = {"Perspective", "Orthographic"};
                int         projIdx     = static_cast<int>(cc->camera.GetProjection());
                bool        camChanged  = false;
                if (ImGui::Combo("Projection", &projIdx, projNames, 2)) {
                    camChanged = true;
                }

                f32 fovDeg    = math::ToDegrees(cc->camera.GetFovYRadians());
                f32 orthoSize = cc->camera.GetOrthoSize();
                f32 nearPlane = cc->camera.GetNearPlane();
                f32 farPlane  = cc->camera.GetFarPlane();

                if (projIdx == static_cast<int>(CameraProjection::Perspective)) {
                    if (ImGui::SliderFloat("FOV (deg)", &fovDeg, 15.0f, 120.0f)) {
                        camChanged = true;
                    }
                } else {
                    if (ImGui::DragFloat("Ortho Size", &orthoSize, 0.1f, 0.1f, 200.0f)) {
                        camChanged = true;
                    }
                }

                if (ImGui::DragFloat("Near", &nearPlane, 0.01f, 0.005f, 50.0f)) {
                    camChanged = true;
                }
                if (ImGui::DragFloat("Far", &farPlane, 1.0f, nearPlane + 0.1f, 5000.0f)) {
                    camChanged = true;
                }

                if (camChanged) {
                    const f32 safeNear = std::max(nearPlane, 0.005f);
                    const f32 safeFar  = std::max(farPlane, safeNear + 0.1f);
                    const f32 aspect   = cc->camera.GetAspectRatio();
                    if (projIdx == static_cast<int>(CameraProjection::Perspective)) {
                        (void)cc->camera.SetPerspective(math::ToRadians(fovDeg), aspect, safeNear, safeFar);
                    } else {
                        (void)cc->camera.SetOrthographic(std::max(orthoSize, 0.1f), aspect, safeNear, safeFar);
                    }
                }

                if (ImGui::Button("Remove CameraComponent")) {
                    reg.remove<CameraComponent>(m_selectedEntity);
                }
            } else {
                if (ImGui::Button("Add CameraComponent")) {
                    CameraComponent newCam{};
                    (void)newCam.camera.SetPerspective(math::ToRadians(55.0f), 16.0f / 9.0f, 0.1f, 500.0f);
                    newCam.isPrimary = !HasAnyPrimaryCamera(activeScene);
                    reg.emplace<CameraComponent>(m_selectedEntity, newCam);
                }
            }
        }

        // 4. LightComponent
        if (ImGui::CollapsingHeader("Light", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (auto* lc = reg.try_get<LightComponent>(m_selectedEntity)) {
                ImGui::Checkbox("Enabled##Light", &lc->enabled);
                const char* lightTypes[] = {"Directional", "Point", "Spot"};
                int         typeIdx      = static_cast<int>(lc->type);
                if (ImGui::Combo("Type", &typeIdx, lightTypes, 3)) {
                    lc->type = static_cast<LightType>(typeIdx);
                }
                f32 col[3] = {lc->color.x, lc->color.y, lc->color.z};
                if (ImGui::ColorEdit3("Color", col)) {
                    lc->color = Vec3{col[0], col[1], col[2]};
                }
                ImGui::DragFloat("Intensity", &lc->intensity, 0.1f, 0.0f, 100.0f);
                if (lc->type != LightType::Directional) {
                    ImGui::DragFloat("Range", &lc->range, 0.25f, 0.1f, 200.0f);
                }
                if (lc->type == LightType::Spot) {
                    f32 innerDeg = math::ToDegrees(lc->innerConeAngleRadians);
                    f32 outerDeg = math::ToDegrees(lc->outerConeAngleRadians);
                    if (ImGui::SliderFloat("Inner Cone (deg)", &innerDeg, 1.0f, 80.0f)) {
                        lc->innerConeAngleRadians = math::ToRadians(innerDeg);
                    }
                    if (ImGui::SliderFloat("Outer Cone (deg)", &outerDeg, 1.0f, 89.0f)) {
                        lc->outerConeAngleRadians = math::ToRadians(outerDeg);
                    }
                }
                ImGui::Checkbox("Cast Shadows", &lc->castShadows);
                lc->Sanitize();

                if (ImGui::Button("Remove LightComponent")) {
                    reg.remove<LightComponent>(m_selectedEntity);
                }
            } else {
                if (ImGui::Button("Add LightComponent")) {
                    LightComponent newLight{};
                    newLight.type      = LightType::Point;
                    newLight.intensity = 4.0f;
                    newLight.range     = 10.0f;
                    reg.emplace<LightComponent>(m_selectedEntity, newLight);
                }
            }
        }

        // 5. MeshComponent + Material PBR (Live)
        if (auto* mc = reg.try_get<MeshComponent>(m_selectedEntity)) {
            if (ImGui::CollapsingHeader("Mesh", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("Visible", &mc->visible);
                ImGui::Text("Mesh Asset ID: %u", mc->meshAssetId);
                ImGui::Text("Material Asset ID: %u", mc->materialAssetId);
                if (mc->localBounds.IsValid()) {
                    ImGui::Text("Local Bounds Min: (%.2f, %.2f, %.2f)",
                                mc->localBounds.min.x, mc->localBounds.min.y, mc->localBounds.min.z);
                    ImGui::Text("Local Bounds Max: (%.2f, %.2f, %.2f)",
                                mc->localBounds.max.x, mc->localBounds.max.y, mc->localBounds.max.z);
                }
            }

            if (mc->materialAssetId > 0U) {
                if (const MaterialData* currentMat = m_renderer.GetMaterialData(mc->materialAssetId)) {
                    if (ImGui::CollapsingHeader("Material PBR (Live)", ImGuiTreeNodeFlags_DefaultOpen)) {
                        MaterialData edited  = *currentMat;
                        bool         matEdit = false;

                        ImGui::TextDisabled("Name: %s (Slot %u)", edited.name.c_str(), mc->materialAssetId);
                        f32 baseCol[4] = {
                            edited.baseColorFactor.x,
                            edited.baseColorFactor.y,
                            edited.baseColorFactor.z,
                            edited.baseColorFactor.w
                        };
                        if (ImGui::ColorEdit4("Base Color", baseCol)) {
                            edited.baseColorFactor = Vec4{baseCol[0], baseCol[1], baseCol[2], baseCol[3]};
                            matEdit                = true;
                        }
                        if (ImGui::SliderFloat("Metallic", &edited.metallicFactor, 0.0f, 1.0f)) {
                            matEdit = true;
                        }
                        if (ImGui::SliderFloat("Roughness", &edited.roughnessFactor, kMinMaterialRoughness, 1.0f)) {
                            matEdit = true;
                        }
                        f32 emis[3] = {edited.emissiveFactor.x, edited.emissiveFactor.y, edited.emissiveFactor.z};
                        if (ImGui::DragFloat3("Emissive (HDR)", emis, 0.05f, 0.0f, 20.0f)) {
                            edited.emissiveFactor = Vec3{emis[0], emis[1], emis[2]};
                            matEdit               = true;
                        }
                        if (ImGui::SliderFloat("Occlusion Strength", &edited.occlusionStrength, 0.0f, 1.0f)) {
                            matEdit = true;
                        }
                        if (ImGui::Checkbox("Double Sided", &edited.doubleSided)) {
                            matEdit = true;
                        }

                        if (matEdit) {
                            (void)m_renderer.UpdateMaterial(mc->materialAssetId, edited);
                        }
                    }
                }
            }
        }
    }
    ImGui::End();
}

void EditorApp::DrawModuleManagerPanel() noexcept {
    if (!m_showModules) {
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(340.0f, 340.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Module Manager", &m_showModules)) {
        ImGui::TextDisabled("Template: %s | Target Tier: %s",
                            ToString(m_project.templateType),
                            ToString(m_project.targetTier));
        ImGui::Separator();

        for (const ModuleDescriptor& desc : kModuleDescriptors) {
            bool enabled = HasFlag(m_project.enabledModules, desc.flag);
            const char* scopeTag = desc.editorOnly ? "[Editor]" : "[Runtime]";
            char label[96]{};
            std::snprintf(label, sizeof(label), "%s %s", ToString(desc.flag), scopeTag);

            if (desc.flag == ProjectModuleFlags::Core) {
                ImGui::BeginDisabled();
                ImGui::Checkbox(label, &enabled);
                ImGui::EndDisabled();
            } else {
                if (ImGui::Checkbox(label, &enabled)) {
                    if (enabled) {
                        m_project.enabledModules = m_project.enabledModules | desc.flag;
                        if (desc.flag == ProjectModuleFlags::CsmShadows) m_frameConfig.shadows.enabled = true;
                        if (desc.flag == ProjectModuleFlags::BloomHdr) m_frameConfig.postProcess.bloomEnabled = true;
                        if (desc.flag == ProjectModuleFlags::IblEnvironment) m_frameConfig.enableIbl = true;
                    } else {
                        ModuleAuditContext auditCtx{};
                        auditCtx.activeScene     = &GetActiveScene();
                        auditCtx.activeSceneName = m_project.defaultScene.empty() ? "ActiveScene" : m_project.defaultScene.c_str();
                        auditCtx.renderer        = &m_renderer;
                        auditCtx.iblEnabled      = m_frameConfig.enableIbl;
                        auditCtx.telemetryActive = HasFlag(m_project.enabledModules, ProjectModuleFlags::Telemetry);

                        ModuleAuditReport report = AuditModuleRemoval(desc.flag, auditCtx);
                        if (report.isRequiredCore) {
                            m_statusMessage = report.summary;
                        } else if (report.hasActiveUsage) {
                            m_pendingAuditReport   = std::move(report);
                            m_openModuleAuditPopup = true;
                        } else {
                            m_project.enabledModules = static_cast<ProjectModuleFlags>(
                                static_cast<u32>(m_project.enabledModules) & ~static_cast<u32>(desc.flag));
                            SyncFrameConfigWithProjectModules();
                            m_statusMessage = report.summary;
                        }
                    }
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(?)");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", desc.description);
            }
        }
    }
    ImGui::End();
}

void EditorApp::DrawGpuProfilerPanel() noexcept {
    if (!m_showProfiler) {
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(420.0f, 320.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("GPU Profiler", &m_showProfiler)) {
        ImGui::Text("FPS: %.1f | Frame (EMA): %.2f ms | GPU: %.3f ms",
                    m_smoothedFps,
                    m_smoothedCpuMs,
                    m_lastMetrics.totalGpuTimeMs);
        ImGui::Text("Draws: %u | Culled: %u | ShadowCasters: %u | LocalLights: %u | Passes: %u/%u",
                    m_lastMetrics.submittedMeshes,
                    m_lastMetrics.culledMeshes,
                    m_lastMetrics.shadowCasters,
                    m_lastMetrics.activeLocalLights,
                    m_lastMetrics.executedGraphPasses,
                    m_lastMetrics.culledGraphPasses);
        if (m_lastMetrics.indirectMeshShaderPathActive) {
            ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.85f, 1.0f),
                               "Path: Mesh Shader (Indirect) | IndirectMeshDispatches: %u",
                               m_lastMetrics.submittedIndirectMeshTaskDispatches);
        } else if (m_lastMetrics.gpuDrivenPathActive) {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f),
                               "Path: Primary (GPU-Driven) | IndirectDraws: %u",
                               m_lastMetrics.submittedIndirectDraws);
        } else if (m_lastMetrics.meshShaderPathActive) {
            ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f),
                               "Path: Mesh Shader (Direct) | TaskDispatches: %u",
                               m_lastMetrics.submittedMeshTaskDispatches);
        } else {
            ImGui::Text("Path: Primary (CPU) | Draws: %u",
                        m_lastMetrics.submittedMeshletDraws);
        }

        if (m_lastMetrics.gpuDrivenPathActive) {
            const GpuCullStats& gs = m_lastMetrics.gpuCullStats;
            const u32 totalGpuInst = gs.visibleInstanceCount + gs.frustumCulledInstanceCount;
            ImGui::Text("GPU Inst: %u/%u (frustumCulled=%u)",
                        gs.visibleInstanceCount,
                        totalGpuInst,
                        gs.frustumCulledInstanceCount);
            ImGui::Text("GPU Meshlets: %u/%u (frustum=%u cone=%u hiZ=%u disocc=%u ovf=%u)",
                        gs.visibleMeshletCount,
                        gs.totalCandidateMeshlets,
                        gs.frustumCulledMeshletCount,
                        gs.coneCulledMeshletCount,
                        gs.hiZCulledMeshletCount,
                        gs.hiZDisoccludedMeshletCount,
                        gs.overflowedDrawCount);
            const char* hiZState = m_lastMetrics.hiZCullingActive
                                       ? (m_lastMetrics.hiZTwoPhaseActive ? "ON(2-Phase)" : "ON(1-Phase)")
                                       : "OFF";
            ImGui::Text("Buckets: single=%u double=%u | LODs: [%u/%u/%u/%u] | Hi-Z: %s%s",
                        gs.singleSidedDrawCount,
                        gs.doubleSidedDrawCount,
                        gs.lodInstanceCounts[0],
                        gs.lodInstanceCounts[1],
                        gs.lodInstanceCounts[2],
                        gs.lodInstanceCounts[3],
                        hiZState,
                        m_lastMetrics.cullingCameraFrozen ? " [FROZEN]" : "");
        } else {
            ImGui::Text("Meshlets: %u/%u (culled %u) | Draws: %u | LODs: [%u/%u/%u/%u]",
                        m_lastMetrics.visibleMeshlets,
                        m_lastMetrics.totalMeshlets,
                        m_lastMetrics.culledMeshlets,
                        m_lastMetrics.submittedMeshletDraws,
                        m_lastMetrics.lodEntityCounts[0],
                        m_lastMetrics.lodEntityCounts[1],
                        m_lastMetrics.lodEntityCounts[2],
                        m_lastMetrics.lodEntityCounts[3]);
        }
        ImGui::Checkbox("Animate Demo Lights", &m_animateLights);
        ImGui::Separator();

        ImGui::PlotLines("Frame ms (120f)",
                         m_cpuHistoryMs.data(),
                         static_cast<int>(kProfilerHistorySize),
                         static_cast<int>(m_historyWriteIndex),
                         nullptr,
                         0.0f,
                         m_cpuPlotCeilingMs,
                         ImVec2(0.0f, 52.0f));
        ImGui::PlotLines("GPU ms (120f)",
                         m_gpuHistoryMs.data(),
                         static_cast<int>(kProfilerHistorySize),
                         static_cast<int>(m_historyWriteIndex),
                         nullptr,
                         0.0f,
                         m_gpuPlotCeilingMs,
                         ImVec2(0.0f, 52.0f));

        ImGui::Separator();
        if (ImGui::BeginTable("RenderGraphPassTimings", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("RenderGraph Pass", ImGuiTableColumnFlags_WidthStretch, 0.45f);
            ImGui::TableSetupColumn("GPU (ms)", ImGuiTableColumnFlags_WidthFixed, 72.0f);
            ImGui::TableSetupColumn("Share", ImGuiTableColumnFlags_WidthStretch, 0.55f);
            ImGui::TableHeadersRow();

            const f64 totalMs = std::max(m_lastMetrics.totalGpuTimeMs, 1e-4);
            for (const RgPassTiming& t : m_lastMetrics.passTimings) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(t.passName != nullptr ? t.passName : "<pass>");
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%.3f", t.gpuTimeMs);
                ImGui::TableSetColumnIndex(2);
                const f32 frac = static_cast<f32>(std::clamp(t.gpuTimeMs / totalMs, 0.0, 1.0));
                ImGui::ProgressBar(frac, ImVec2(-1.0f, 14.0f), "");
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void EditorApp::DrawProjectWizardModal() noexcept {
    if (m_openProjectWizardPopup) {
        ImGui::OpenPopup("Project Wizard");
        m_openProjectWizardPopup = false;
    }

    if (ImGui::BeginPopupModal("Project Wizard", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("Project Name", m_wizardProjectName, sizeof(m_wizardProjectName));
        ImGui::InputText("Root Directory", m_wizardRootDir, sizeof(m_wizardRootDir));

        const char* tplNames[] = {"Minimal2D", "Industrial3D", "TelemetryTwin", "HeadlessSimulation"};
        ImGui::Combo("Template", &m_wizardTemplateIndex, tplNames, 4);

        const auto selectedTpl = static_cast<ProjectTemplate>(std::clamp(m_wizardTemplateIndex, 0, 3));
        const ProjectModuleFlags previewMods = GetDefaultModulesForTemplate(selectedTpl);

        ImGui::Separator();
        ImGui::Text("Enabled Modules Preview:");
        for (const ModuleDescriptor& desc : kModuleDescriptors) {
            if (HasFlag(previewMods, desc.flag)) {
                ImGui::BulletText("%s %s", ToString(desc.flag), desc.editorOnly ? "(Editor)" : "(Runtime)");
            }
        }

        ImGui::Separator();
        if (ImGui::Button("Create Project (.ixproj)")) {
            ProjectManifest newManifest = MakeDefaultProjectManifest(
                m_wizardProjectName, m_wizardRootDir, selectedTpl);
            std::filesystem::path savedPath{};
            std::string           err{};
            if (CreateProjectOnDisk(newManifest, &savedPath, &err)) {
                m_project         = std::move(newManifest);
                m_projectFilePath = savedPath;
                SyncFrameConfigWithProjectModules();
                m_statusMessage = "Created project: " + savedPath.string();
                ImGui::CloseCurrentPopup();
            } else {
                m_statusMessage = "Project creation failed: " + err;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorApp::DrawModuleAuditModal() noexcept {
    if (m_openModuleAuditPopup) {
        ImGui::OpenPopup("Module Removal Audit");
        m_openModuleAuditPopup = false;
    }

    if (ImGui::BeginPopupModal("Module Removal Audit", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Module: %s", ToString(m_pendingAuditReport.moduleFlag));
        ImGui::TextWrapped("%s", m_pendingAuditReport.summary.c_str());
        ImGui::Separator();

        if (ImGui::BeginTable("AuditRefsTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(640.0f, 220.0f))) {
            ImGui::TableSetupColumn("Scene");
            ImGui::TableSetupColumn("Entity");
            ImGui::TableSetupColumn("Component");
            ImGui::TableSetupColumn("Detail");
            ImGui::TableHeadersRow();

            for (const ModuleUsageReference& ref : m_pendingAuditReport.references) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(ref.sceneName.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(ref.entityName.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(ref.componentName.c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(ref.detail.c_str());
            }
            ImGui::EndTable();
        }

        ImGui::Separator();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();

        Entity firstInspectable = kNullEntity;
        Scene& activeScene      = GetActiveScene();
        for (const ModuleUsageReference& ref : m_pendingAuditReport.references) {
            if (ref.entity != kNullEntity && activeScene.IsValid(ref.entity)) {
                firstInspectable = ref.entity;
                break;
            }
        }
        if (firstInspectable == kNullEntity) ImGui::BeginDisabled();
        if (ImGui::Button("Inspect Entity")) {
            m_selectedEntity = firstInspectable;
            m_showInspector  = true;
            ImGui::CloseCurrentPopup();
        }
        if (firstInspectable == kNullEntity) ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("Disable Anyway")) {
            m_project.enabledModules = static_cast<ProjectModuleFlags>(
                static_cast<u32>(m_project.enabledModules) & ~static_cast<u32>(m_pendingAuditReport.moduleFlag));
            SyncFrameConfigWithProjectModules();
            m_statusMessage = std::string("Disabled module: ") + ToString(m_pendingAuditReport.moduleFlag);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorApp::DrawAssetPathModals() noexcept {
    if (m_openProjectPathPopup) {
        ImGui::OpenPopup("Open Project (.ixproj)");
        m_openProjectPathPopup = false;
    }
    if (ImGui::BeginPopupModal("Open Project (.ixproj)", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("Manifest Path", m_openProjectPathBuf, sizeof(m_openProjectPathBuf));
        if (ImGui::Button("Open")) {
            ProjectManifest loaded{};
            std::string     err{};
            if (LoadProjectManifest(m_openProjectPathBuf, loaded, &err)) {
                m_project         = std::move(loaded);
                m_projectFilePath = m_openProjectPathBuf;
                SyncFrameConfigWithProjectModules();
                m_statusMessage = "Opened project: " + m_project.name;
                ImGui::CloseCurrentPopup();
            } else {
                m_statusMessage = "Open failed: " + err;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (m_openSaveScenePopup) {
        ImGui::OpenPopup("Save Scene (.ixscene)");
        m_openSaveScenePopup = false;
    }
    if (ImGui::BeginPopupModal("Save Scene (.ixscene)", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("Scene File Path", m_saveScenePathBuf, sizeof(m_saveScenePathBuf));
        if (ImGui::Button("Save")) {
            if (SaveCurrentSceneToFile(m_saveScenePathBuf)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (m_openLoadScenePopup) {
        ImGui::OpenPopup("Load Scene (.ixscene)");
        m_openLoadScenePopup = false;
    }
    if (ImGui::BeginPopupModal("Load Scene (.ixscene)", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("Scene File Path", m_loadScenePathBuf, sizeof(m_loadScenePathBuf));
        if (ImGui::Button("Load")) {
            if (LoadSceneFromIxSceneFile(m_loadScenePathBuf)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (m_openGltfPopup) {
        ImGui::OpenPopup("Load glTF / GLB");
        m_openGltfPopup = false;
    }
    if (ImGui::BeginPopupModal("Load glTF / GLB", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("glTF Path", m_gltfPathBuf, sizeof(m_gltfPathBuf));
        if (ImGui::Button("Load")) {
            if (LoadExternalGltfScene(m_gltfPathBuf)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (m_openHdrPopup) {
        ImGui::OpenPopup("Load HDR Environment");
        m_openHdrPopup = false;
    }
    if (ImGui::BeginPopupModal("Load HDR Environment", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("HDR Path", m_hdrPathBuf, sizeof(m_hdrPathBuf));
        if (ImGui::Button("Load")) {
            if (LoadEnvironmentHdr(m_hdrPathBuf)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorApp::PrepareDefaultExportOutputDir() noexcept {
    const ExportTargetPlatform target = static_cast<ExportTargetPlatform>(std::clamp(m_exportTargetIndex, 0, 2));
    const std::string projName = m_project.name.empty() ? std::string("IxionProject") : m_project.name;
    std::snprintf(m_exportOutputDirBuf,
                  sizeof(m_exportOutputDirBuf),
                  "exports/%s_%s",
                  projName.c_str(),
                  ToString(target));
    m_exportTierIndex    = static_cast<int>(m_project.targetTier);
    m_hasExportResult    = false;
    m_exportPreflight    = ExportPreflightReport{};
    m_exportInvokeDocker = false;
}

void EditorApp::DrawExportProjectModal() noexcept {
    if (m_openExportModal) {
        ImGui::OpenPopup("Export Project");
        m_openExportModal = false;
    }

    if (ImGui::BeginPopupModal("Export Project", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const char* targetLabels[] = {
            "Windows x64 (Native - Zero Docker)",
            "Linux x64 (Native - Zero Docker)",
            "Embedded Linux ARM64 (Docker on-demand)"
        };
        if (ImGui::Combo("Target Platform", &m_exportTargetIndex, targetLabels, 3)) {
            const ExportTargetPlatform newTarget = static_cast<ExportTargetPlatform>(std::clamp(m_exportTargetIndex, 0, 2));
            const std::string projName = m_project.name.empty() ? std::string("IxionProject") : m_project.name;
            std::snprintf(m_exportOutputDirBuf,
                          sizeof(m_exportOutputDirBuf),
                          "exports/%s_%s",
                          projName.c_str(),
                          ToString(newTarget));
            m_exportPreflight    = ExportPreflightReport{};
            m_exportInvokeDocker = false;
            m_hasExportResult    = false;
        }

        const char* tierLabels[] = {
            "Tier 0 (HMI / Constrained)",
            "Tier 1 (Embedded / Industrial Vulkan)",
            "Tier 2 (Workstation)"
        };
        ImGui::Combo("Target Tier", &m_exportTierIndex, tierLabels, 3);
        ImGui::InputText("Output Directory", m_exportOutputDirBuf, sizeof(m_exportOutputDirBuf));

        const char* maxDimLabels[] = {"512", "1024", "2048", "4096"};
        const u32   maxDimValues[] = {512U, 1024U, 2048U, 4096U};
        ImGui::Combo("Max Texture Dim", &m_exportMaxDimIndex, maxDimLabels, 4);

        const ExportTargetPlatform selectedTarget =
            static_cast<ExportTargetPlatform>(std::clamp(m_exportTargetIndex, 0, 2));
        const char* astcLabels[] = {"4x4", "6x6", "8x8"};
        if (selectedTarget == ExportTargetPlatform::EmbeddedLinuxArm64) {
            ImGui::Combo("ASTC Block Size", &m_exportAstcBlockIndex, astcLabels, 3);
        }
        ImGui::Checkbox("Fast Texture Compression", &m_exportFastCompression);

        auto buildCurrentConfig = [&]() -> ExportConfig {
            ExportConfig cfg{};
            cfg.target                 = selectedTarget;
            cfg.targetTier             = static_cast<TierLevel>(std::clamp(m_exportTierIndex, 0, 2));
            cfg.outputDirectory        = m_exportOutputDirBuf;
            cfg.runtimeBinaryPath      = IXION_RUNTIME_EXECUTABLE_PATH;
            cfg.assetBakerPath         = IXION_ASSET_BAKER_EXECUTABLE_PATH;
            cfg.shaderDirectory        = IXION_RENDER_SHADER_DIR;
            cfg.repoRootDirectory      = IXION_REPO_ROOT_DIR;
            cfg.astcBlockSize          = astcLabels[std::clamp(m_exportAstcBlockIndex, 0, 2)];
            cfg.maxTextureDim          = maxDimValues[std::clamp(m_exportMaxDimIndex, 0, 3)];
            cfg.fastTextureCompression = m_exportFastCompression;
            cfg.invokeDockerBuild      = (selectedTarget == ExportTargetPlatform::EmbeddedLinuxArm64) &&
                                         m_exportInvokeDocker &&
                                         m_exportPreflight.dockerAvailable;
            return cfg;
        };

        ImGui::Separator();

        // Dynamic ADR-010 indicator
        if (!TargetRequiresDocker(selectedTarget)) {
            ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f),
                               "No external dependencies required (ADR-010).");
        } else {
            ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.30f, 1.0f),
                               "Docker is required ONLY for ARM64 embedded cross-compile (ADR-010).");
            if (ImGui::Button("Check Docker Status")) {
                const ExportConfig probeCfg = buildCurrentConfig();
                m_exportPreflight           = RunExportPreflight(m_project, probeCfg, true);
                if (!m_exportPreflight.dockerAvailable) {
                    m_exportInvokeDocker = false;
                }
            }
            ImGui::SameLine();
            if (!m_exportPreflight.dockerChecked) {
                ImGui::TextDisabled("Status: Not checked (asset package + scripts still export without Docker)");
            } else if (m_exportPreflight.dockerAvailable) {
                ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f), "Status: Docker Ready");
            } else {
                ImGui::TextColored(ImVec4(0.95f, 0.40f, 0.35f, 1.0f),
                                   "Status: %s", ToString(m_exportPreflight.status));
            }
            if (m_exportPreflight.dockerChecked && !m_exportPreflight.dockerAvailable &&
                !m_exportPreflight.remediationHint.empty()) {
                ImGui::TextWrapped("%s", m_exportPreflight.remediationHint.c_str());
            }

            const bool canInvokeDocker = m_exportPreflight.dockerChecked && m_exportPreflight.dockerAvailable;
            if (!canInvokeDocker) {
                ImGui::BeginDisabled();
            }
            ImGui::Checkbox("Invoke Docker cross-compile during export", &m_exportInvokeDocker);
            if (!canInvokeDocker) {
                ImGui::EndDisabled();
            }
        }

        // Modular trimming preview from project.ixproj
        ImGui::Separator();
        const bool render3dOn = HasFlag(m_project.enabledModules, ProjectModuleFlags::Render3D);
        ImGui::Text("Modular Trimming (project.ixproj - %s):", ToString(m_project.templateType));
        ImGui::BulletText("3D Shaders (16 .spv): %s",
                          render3dOn ? "INCLUDED (Render3D enabled)" : "OMITTED (Render3D disabled)");
        ImGui::BulletText("Active Scene Source: %s",
                          m_sceneMeta.sourceGltf.empty()
                              ? "Procedural / Direct .ixscene"
                              : m_sceneMeta.sourceGltf.c_str());

        if (m_hasExportResult) {
            ImGui::Separator();
            const ImVec4 col = m_lastExportResult.success
                                   ? ImVec4(0.35f, 0.90f, 0.45f, 1.0f)
                                   : ImVec4(0.95f, 0.35f, 0.35f, 1.0f);
            ImGui::TextColored(col, "%s: %s",
                               m_lastExportResult.success ? "SUCCESS" : "ERROR",
                               m_lastExportResult.message.c_str());
            if (m_lastExportResult.success) {
                const f64 kb = static_cast<f64>(m_lastExportResult.totalExportedBytes) / 1024.0;
                if (kb >= 1024.0) {
                    ImGui::Text("Output: %s | Files: %zu | Shaders: %u | Size: %.2f MB",
                                m_lastExportResult.outputDirectory.string().c_str(),
                                m_lastExportResult.generatedFiles.size(),
                                m_lastExportResult.copiedShaderCount,
                                kb / 1024.0);
                } else {
                    ImGui::Text("Output: %s | Files: %zu | Shaders: %u | Size: %.1f KB",
                                m_lastExportResult.outputDirectory.string().c_str(),
                                m_lastExportResult.generatedFiles.size(),
                                m_lastExportResult.copiedShaderCount,
                                kb);
                }
            }
        }

        ImGui::Separator();
        if (ImGui::Button("Run Export")) {
            EnsureBuiltinPrimitiveMetadata();
            SyncSerializedMaterialsMetadata();
            const ExportConfig cfg = buildCurrentConfig();
            m_lastExportResult     = ExportProject(m_project, m_scene, m_sceneMeta, cfg);
            m_hasExportResult      = true;
            m_statusMessage        = m_lastExportResult.message;
        }
        ImGui::SameLine();
        if (ImGui::Button("Close")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorApp::BuildEditorUi(u32 activeFrameSlot) noexcept {
    const ImGuiID dockspaceId = ImGui::DockSpaceOverViewport(
        0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

    if (!m_dockLayoutInitialized || m_requestResetDockLayout) {
        const ImGuiDockNode* existingNode   = ImGui::DockBuilderGetNode(dockspaceId);
        const bool           hasSavedSplits = (existingNode != nullptr && existingNode->IsSplitNode());
        if (m_requestResetDockLayout || !hasSavedSplits) {
            BuildDefaultDockLayout(static_cast<u32>(dockspaceId));
        }
        m_dockLayoutInitialized  = true;
        m_requestResetDockLayout = false;
    }

    DrawMainMenuBar();
    DrawViewportPanel(activeFrameSlot);
    DrawHierarchyPanel();
    DrawInspectorPanel();
    DrawModuleManagerPanel();
    DrawGpuProfilerPanel();
    DrawProjectWizardModal();
    DrawModuleAuditModal();
    DrawAssetPathModals();
    DrawExportProjectModal();

    if (m_showDemoWindow) {
        ImGui::ShowDemoWindow(&m_showDemoWindow);
    }
}

int EditorApp::Run() noexcept {
    if (!m_initialized) {
        return 1;
    }

    InputState input{};
    auto       lastTime = std::chrono::steady_clock::now();

    while (m_window->IsOpen()) {
        if (m_options.maxFrames > 0ULL && m_renderedFrames >= m_options.maxFrames) {
            break;
        }

        const auto frameStart = std::chrono::steady_clock::now();
        const f32  dt         = std::clamp(std::chrono::duration<f32>(frameStart - lastTime).count(), 1e-4f, 0.1f);
        lastTime              = frameStart;
        m_elapsedSeconds     += dt;

        // Monitor external IxionRuntime Play window: auto-stop & restore snapshot when child closes
        if (m_playController.IsPlaying() && m_playProcessLaunched && !m_playProcess.IsRunning()) {
            StopPlaySession();
        }

        m_window->PollEvents(input);
        if (!m_window->IsOpen()) {
            break;
        }

        if (m_window->IsMinimized()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (m_window->ConsumeResizedFlag()) {
            const u32 newW = m_window->GetWidth();
            const u32 newH = m_window->GetHeight();
            if (newW > 0U && newH > 0U) {
                m_device->WaitIdle();
                (void)m_swapchain->Resize(newW, newH);
            }
        }

        // Apply deferred viewport resize safely before building ImDrawData for this frame
        if (m_desiredVpWidth != m_vpWidth || m_desiredVpHeight != m_vpHeight) {
            const u32 targetW = std::max(m_desiredVpWidth, 64U);
            const u32 targetH = std::max(m_desiredVpHeight, 64U);
            m_device->WaitIdle();
            if (CreateViewportTextures(targetW, targetH) && m_renderer.OnResize(targetW, targetH)) {
                (void)m_camera.SetAspectRatio(static_cast<f32>(targetW) / static_cast<f32>(targetH));
            }
        }

        // Resolve primary scene camera availability before building UI so Runtime mode draws black canvas if absent
        const f32 vpAspect = (m_vpHeight > 0U)
                                 ? (static_cast<f32>(m_vpWidth) / static_cast<f32>(m_vpHeight))
                                 : (16.0f / 9.0f);
        Camera runtimeCam{};
        GetActiveScene().UpdateWorldTransforms();
        m_runtimeCameraValid = ResolvePrimarySceneCamera(GetActiveScene(), vpAspect, runtimeCam);

        const u32 activeFrameSlot = m_swapchain->GetCurrentFrameIndex() % kViewportBufferCount;

        m_imguiBridge.BeginFrame(*m_window, input, dt, m_swapchain->GetWidth(), m_swapchain->GetHeight());
        if (input.IsKeyPressed(KeyCode::Escape) && !m_imguiBridge.WantCaptureKeyboard()) {
            if (m_playController.IsPlaying()) {
                StopPlaySession();
            } else {
                m_window->RequestClose();
                break;
            }
        }

        ImGui::NewFrame();
        BuildEditorUi(activeFrameSlot);

        UpdateViewportCamera(input, dt);
        UpdateAnimatedLights(m_elapsedSeconds);
        Scene& activeScene = GetActiveScene();
        activeScene.UpdateWorldTransforms();
        m_runtimeCameraValid = ResolvePrimarySceneCamera(activeScene, vpAspect, runtimeCam);

        ImGui::Render();

        u32 imageIndex = 0U;
        const RhiResult acquireRes = m_swapchain->AcquireNextImage(imageIndex);
        if (acquireRes == RhiResult::OutOfDate || acquireRes == RhiResult::Suboptimal) {
            m_device->WaitIdle();
            (void)m_swapchain->Resize(m_window->GetWidth(), m_window->GetHeight());
            continue;
        }
        if (acquireRes == RhiResult::Minimized) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (acquireRes != RhiResult::Success) {
            IX_LOG_ERROR("Editor", "AcquireNextImage failed (%s).", ToString(acquireRes));
            break;
        }

        const u32   frameIndex = m_swapchain->GetCurrentFrameIndex() % kViewportBufferCount;
        ImDrawData* drawData   = ImGui::GetDrawData();
        if (!m_imguiRenderer.PrepareFrame(frameIndex, drawData)) {
            IX_LOG_ERROR("Editor", "ImGuiRhiRenderer::PrepareFrame failed.");
            break;
        }

        IRhiCommandList* cmd = m_device->BeginCommandList();
        if (cmd == nullptr) {
            IX_LOG_ERROR("Editor", "BeginCommandList failed.");
            break;
        }

        // 1. Render 3D Viewport offscreen into m_viewportColor[frameIndex]
        const bool shouldRender3D =
            HasFlag(m_project.enabledModules, ProjectModuleFlags::Render3D) &&
            (m_viewportMode == ViewportMode::Scene || m_runtimeCameraValid);

        if (shouldRender3D) {
            const RhiTextureDesc vpDesc{
                m_vpWidth,
                m_vpHeight,
                1U,
                RhiFormat::RGBA8_SRGB,
                RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
                "EditorViewportColor"
            };

            const Camera& activeCam = (m_viewportMode == ViewportMode::Runtime) ? runtimeCam : m_camera;
            ForwardPlusFrameConfig effectiveCfg = m_frameConfig;
            effectiveCfg.timeSeconds = m_elapsedSeconds;
            if (m_viewportMode == ViewportMode::Runtime) {
                effectiveCfg.debugMode             = ForwardPlusDebugMode::Pbr;
                effectiveCfg.shadows.debugCascades = false;
                effectiveCfg.wireframe             = false;
            }

            if (!m_renderer.RenderToTexture(*cmd,
                                            frameIndex,
                                            m_viewportColor[frameIndex],
                                            vpDesc,
                                            m_viewportLayouts[frameIndex],
                                            RhiTextureLayout::ShaderReadOnly,
                                            activeScene,
                                            activeCam,
                                            effectiveCfg)) {
                IX_LOG_ERROR("Editor", "ForwardPlusRenderer::RenderToTexture failed.");
                (void)cmd->End();
                break;
            }
            m_viewportLayouts[frameIndex] = RhiTextureLayout::ShaderReadOnly;
        }

        // 2. Render Dear ImGui DockSpace + Viewport image onto swapchain
        RhiRenderPassBeginDesc swapchainRp{};
        swapchainRp.swapchain           = m_swapchain.get();
        swapchainRp.swapchainImageIndex = imageIndex;
        swapchainRp.colorLoadOp         = RhiLoadOp::Clear;
        swapchainRp.colorStoreOp        = RhiStoreOp::Store;
        swapchainRp.clearColor          = RhiClearColor{0.07f, 0.08f, 0.10f, 1.0f};
        swapchainRp.depth.enableDepth   = false;

        cmd->BeginRenderPass(swapchainRp);
        m_imguiRenderer.RenderDrawData(*cmd, frameIndex, drawData);
        cmd->EndRenderPass();

        if (!cmd->End() || !m_device->SubmitCommandList(cmd, m_swapchain.get(), imageIndex)) {
            IX_LOG_ERROR("Editor", "Command submission failed.");
            break;
        }

        const RhiResult presentRes = m_swapchain->Present(imageIndex);
        if (presentRes == RhiResult::OutOfDate || presentRes == RhiResult::Suboptimal) {
            m_device->WaitIdle();
            (void)m_swapchain->Resize(m_window->GetWidth(), m_window->GetHeight());
        } else if (presentRes != RhiResult::Success && presentRes != RhiResult::Minimized) {
            IX_LOG_ERROR("Editor", "Present failed (%s).", ToString(presentRes));
            break;
        }

        // Collect metrics from the previously completed frame slot (safe without stalling current GPU submit)
        if (shouldRender3D && m_renderedFrames > 0ULL) {
            const u32 prevSlot = (frameIndex + kViewportBufferCount - 1U) % kViewportBufferCount;
            (void)m_renderer.CollectFrameMetrics(prevSlot, m_lastMetrics);
        }

        // Unified exponential moving average for frame CPU ms and FPS (eliminates sawtooth jitter)
        const f32 frameDtMs = dt * 1000.0f;
        const f32 gpuMs     = static_cast<f32>(m_lastMetrics.totalGpuTimeMs);
        if (!m_hasSmoothedSample) {
            m_smoothedCpuMs     = frameDtMs;
            m_hasSmoothedSample = true;
        } else {
            constexpr f32 kEmaAlpha = 0.12f;
            m_smoothedCpuMs = m_smoothedCpuMs + kEmaAlpha * (frameDtMs - m_smoothedCpuMs);
        }
        m_smoothedFps = (m_smoothedCpuMs > 1e-3f) ? (1000.0f / m_smoothedCpuMs) : 0.0f;

        m_cpuHistoryMs[m_historyWriteIndex] = m_smoothedCpuMs;
        m_gpuHistoryMs[m_historyWriteIndex] = gpuMs;
        m_historyWriteIndex                 = (m_historyWriteIndex + 1U) % kProfilerHistorySize;

        f32 peakCpu = 16.6f;
        f32 peakGpu = 16.6f;
        for (usize i = 0U; i < kProfilerHistorySize; ++i) {
            peakCpu = std::max(peakCpu, m_cpuHistoryMs[i]);
            peakGpu = std::max(peakGpu, m_gpuHistoryMs[i]);
        }
        m_cpuPlotCeilingMs = std::max(16.6f, m_cpuPlotCeilingMs + 0.08f * (peakCpu * 1.15f - m_cpuPlotCeilingMs));
        m_gpuPlotCeilingMs = std::max(16.6f, m_gpuPlotCeilingMs + 0.08f * (peakGpu * 1.15f - m_gpuPlotCeilingMs));

        ++m_renderedFrames;
    }

    const u64 framesExecuted = m_renderedFrames;
    Shutdown();

    if (m_device) {
        const RhiResourceStats stats = m_device->GetResourceStats();
        const bool clean = !stats.HasLeaks() && stats.allocatedGpuBytes == 0U;
        std::printf("Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu\n",
                    static_cast<unsigned long long>(framesExecuted),
                    stats.HasLeaks() ? "YES" : "NO",
                    stats.allocatedGpuBytes);
        m_device.reset();
        m_window.reset();
        return clean ? 0 : 1;
    }

    return 0;
}

void EditorApp::Shutdown() noexcept {
    // Guarantee child IxionRuntime Play window and temp snapshot are cleaned up first
    if (m_playController.IsPlaying()) {
        StopPlaySession();
    } else if (m_playProcess.IsRunning()) {
        (void)m_playProcess.Terminate();
    }

    if (m_device) {
        m_device->WaitIdle();
    }

    DestroyViewportTextures();
    m_imguiRenderer.Shutdown();
    m_renderer.Shutdown();

    if (m_imguiContext != nullptr) {
        ImGui::DestroyContext(m_imguiContext);
        m_imguiContext = nullptr;
    }

    m_swapchain.reset();
    m_animatedLights.clear();
    m_selectedEntity = kNullEntity;
    m_initialized    = false;
}

} // namespace ixion
