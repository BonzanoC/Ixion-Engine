#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/Capabilities.h"
#include "ixion/core/Types.h"
#include "ixion/editor/ExportPipeline.h"
#include "ixion/editor/ImGuiPlatformBridge.h"
#include "ixion/editor/ImGuiRhiRenderer.h"
#include "ixion/editor/ModuleAuditor.h"
#include "ixion/editor/PlaySessionController.h"
#include "ixion/editor/ProjectManifest.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/SceneSerializer.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/Process.h"
#include "ixion/platform/Window.h"
#include "ixion/render/ForwardPlusRenderer.h"
#include "ixion/rhi/IRhiDevice.h"
#include "ixion/rhi/IRhiSwapchain.h"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct ImGuiContext;

namespace ixion {

struct EditorLaunchOptions {
    std::string          projectPath{};
    std::string          scenePath{};
    std::string          hdrPath{};
    TierConfigOverride   tierOverride{};
    bool                 startWireframe        = false;
    bool                 startStressScene      = false;
    bool                 enableHiZ             = false;
    bool                 disableTwoPhase       = false;
    bool                 forceIndirectFallback = false;
    bool                 freezeCull            = false;
#if defined(NDEBUG)
    bool                 enableValidation      = false;
#else
    bool                 enableValidation      = true;
#endif
    GeometryPipelinePath initialGeometryPath   = GeometryPipelinePath::Auto;
    u64                  maxFrames             = 0ULL; // 0 == interactive until closed
};

class EditorApp {
public:
    EditorApp() = default;
    ~EditorApp();

    EditorApp(const EditorApp&)            = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    bool Initialize(const EditorLaunchOptions& options) noexcept;
    int  Run() noexcept;
    void Shutdown() noexcept;

    static EditorLaunchOptions ParseArgs(int argc, char** argv) noexcept;

private:
    static constexpr u32   kViewportBufferCount = 2U;
    static constexpr usize kProfilerHistorySize = 120U;

    struct AnimatedLightRecord {
        Entity entity      = kNullEntity;
        f32    baseAngle   = 0.0f;
        f32    orbitRadius = 4.0f;
        f32    baseHeight  = 2.0f;
        f32    speed       = 0.5f;
        f32    bobAmp      = 0.5f;
    };

    enum class ViewPreset : u32 {
        PbrIbl = 0U,
        DebugLambert,
        ClusterHeatmap,
        CsmCascades,
        MeshletId,
        LodLevel
    };

    enum class ViewportMode : u8 {
        Scene   = 0U,
        Runtime = 1U
    };

    enum class HierarchyCreateKind : u8 {
        None = 0U,
        Empty,
        Sphere,
        Cube,
        Plane,
        PointLight,
        DirectionalLight,
        MainCamera
    };

    Scene&       GetActiveScene() noexcept;
    const Scene& GetActiveScene() const noexcept;

    bool CreateViewportTextures(u32 width, u32 height) noexcept;
    void DestroyViewportTextures() noexcept;
    void SyncFrameConfigWithProjectModules() noexcept;
    void ApplyViewPreset(ViewPreset preset) noexcept;
    void EnsureBuiltinPrimitiveMetadata() noexcept;
    void SyncSerializedMaterialsMetadata() noexcept;

    void LoadProceduralCalibrationScene() noexcept;
    void LoadIndustrialStressScene() noexcept;
    bool LoadExternalGltfScene(const std::string& path) noexcept;
    bool LoadEnvironmentHdr(const std::string& path) noexcept;
    bool SaveCurrentSceneToFile(const std::string& path) noexcept;
    bool LoadSceneFromIxSceneFile(const std::string& path) noexcept;
    void AddScenePathToProjectManifest(const std::string& path) noexcept;

    void FrameCameraToScene(const AABB& bounds) noexcept;
    void UpdateAnimatedLights(f32 elapsedSeconds) noexcept;
    void UpdateViewportCamera(const InputState& input, f32 dtSeconds) noexcept;

    void   SetPrimaryCameraExclusive(Scene& scene, Entity primaryEntity) noexcept;
    Entity CreateHierarchyEntity(Scene& scene, Entity parent, HierarchyCreateKind kind) noexcept;
    Entity DuplicateEntity(Scene& scene, Entity source) noexcept;
    bool   MatchesHierarchyFilter(const Scene& scene, Entity entity) const noexcept;

    void StartPlaySession() noexcept;
    void StopPlaySession() noexcept;

    void BuildDefaultDockLayout(u32 dockspaceId) noexcept;
    void BuildEditorUi(u32 activeFrameSlot) noexcept;
    void DrawMainMenuBar() noexcept;
    void DrawViewportPanel(u32 activeFrameSlot) noexcept;
    void DrawHierarchyPanel() noexcept;
    void DrawHierarchyNode(Scene& scene, Entity entity) noexcept;
    void DrawInspectorPanel() noexcept;
    void DrawModuleManagerPanel() noexcept;
    void DrawGpuProfilerPanel() noexcept;
    void DrawProjectWizardModal() noexcept;
    void DrawModuleAuditModal() noexcept;
    void DrawAssetPathModals() noexcept;
    void DrawExportProjectModal() noexcept;
    void PrepareDefaultExportOutputDir() noexcept;

    EditorLaunchOptions             m_options{};
    bool                            m_initialized     = false;
    u64                             m_renderedFrames  = 0ULL;

    std::unique_ptr<IWindow>        m_window{};
    std::unique_ptr<IRhiDevice>     m_device{};
    std::unique_ptr<IRhiSwapchain>  m_swapchain{};

    ImGuiContext*                   m_imguiContext    = nullptr;
    ImGuiPlatformBridge             m_imguiBridge{};
    ImGuiRhiRenderer                m_imguiRenderer{};
    ForwardPlusRenderer             m_renderer{};

    TierPolicy                      m_tierPolicy{};
    ProjectManifest                 m_project{};
    std::filesystem::path           m_projectFilePath{};

    Scene                           m_scene{};
    SceneSerializationMetadata      m_sceneMeta{};
    AABB                            m_sceneBounds{};
    std::vector<AnimatedLightRecord> m_animatedLights{};
    bool                            m_animateLights   = true;
    u32                             m_primitiveSphereMeshId = 0U;
    u32                             m_primitiveCubeMeshId   = 0U;
    u32                             m_primitivePlaneMeshId  = 0U;
    AABB                            m_primitiveSphereBounds{};
    AABB                            m_primitiveCubeBounds{};
    AABB                            m_primitivePlaneBounds{};

    // Play/Stop session (ADR-013)
    PlaySessionController           m_playController{};
    PlatformProcess                 m_playProcess{};
    std::filesystem::path           m_playSnapshotPath{};
    bool                            m_playProcessLaunched = false;

    Camera                          m_camera{};
    CameraController                m_cameraController{};
    ForwardPlusFrameConfig          m_frameConfig{};
    ViewPreset                      m_viewPreset      = ViewPreset::PbrIbl;
    ViewportMode                    m_viewportMode    = ViewportMode::Scene;
    bool                            m_runtimeCameraValid = false;

    // Double-buffered offscreen viewport Render-to-Texture targets
    u32                                                   m_vpWidth        = 960U;
    u32                                                   m_vpHeight       = 540U;
    u32                                                   m_desiredVpWidth = 960U;
    u32                                                   m_desiredVpHeight = 540U;
    std::array<RhiTextureHandle, kViewportBufferCount>    m_viewportColor{};
    std::array<RhiTextureLayout, kViewportBufferCount>    m_viewportLayouts{
        RhiTextureLayout::Undefined, RhiTextureLayout::Undefined
    };
    std::array<u64, kViewportBufferCount>                 m_viewportTexIds{0ULL, 0ULL};
    bool                                                  m_viewportHovered   = false;
    bool                                                  m_viewportFocused   = false;
    bool                                                  m_vpLeftPressValid  = false;
    f32                                                   m_vpLeftPressX      = 0.0f;
    f32                                                   m_vpLeftPressY      = 0.0f;

    // Docking layout state
    bool                            m_dockLayoutInitialized  = false;
    bool                            m_requestResetDockLayout = false;

    // Editor selection, hierarchy filter & deferred context-menu mutations
    Entity                          m_selectedEntity  = kNullEntity;
    char                            m_hierarchyFilter[128]{};
    Entity                          m_pendingCreateParent    = kNullEntity;
    HierarchyCreateKind             m_pendingCreateKind      = HierarchyCreateKind::None;
    Entity                          m_pendingDuplicateEntity = kNullEntity;
    Entity                          m_pendingDetachEntity    = kNullEntity;
    Entity                          m_pendingDeleteEntity    = kNullEntity;

    bool                            m_showViewport    = true;
    bool                            m_showHierarchy   = true;
    bool                            m_showInspector   = true;
    bool                            m_showModules     = true;
    bool                            m_showProfiler    = true;
    bool                            m_showDemoWindow  = false;

    // Modals state
    bool                            m_openProjectWizardPopup = false;
    char                            m_wizardProjectName[128] = "MyIndustrialTwin";
    char                            m_wizardRootDir[260]     = "projects/MyIndustrialTwin";
    int                             m_wizardTemplateIndex    = 1; // Industrial3D
    std::string                     m_statusMessage{};

    bool                            m_openProjectPathPopup    = false;
    char                            m_openProjectPathBuf[260] = "";
    bool                            m_openGltfPopup           = false;
    char                            m_gltfPathBuf[260]        = "";
    bool                            m_openHdrPopup            = false;
    char                            m_hdrPathBuf[260]         = "";
    bool                            m_openSaveScenePopup      = false;
    char                            m_saveScenePathBuf[260]   = "scenes/main.ixscene";
    bool                            m_openLoadScenePopup      = false;
    char                            m_loadScenePathBuf[260]   = "scenes/main.ixscene";

    bool                            m_openModuleAuditPopup    = false;
    ModuleAuditReport               m_pendingAuditReport{};

    // Export Project modal state (ADR-010)
    bool                            m_openExportModal         = false;
    int                             m_exportTargetIndex       = 0; // 0=Win64, 1=Linux64, 2=ARM64
    int                             m_exportTierIndex         = 2; // Tier2
    int                             m_exportMaxDimIndex       = 2; // 2048
    int                             m_exportAstcBlockIndex    = 1; // 6x6
    bool                            m_exportFastCompression   = true;
    bool                            m_exportInvokeDocker      = false;
    char                            m_exportOutputDirBuf[260] = "exports/IxionDefaultProject_WindowsX64";
    ExportPreflightReport           m_exportPreflight{};
    bool                            m_hasExportResult         = false;
    ExportResult                    m_lastExportResult{};

    // GPU Profiler rolling ring buffers & smoothed sampling
    ForwardPlusFrameMetrics                 m_lastMetrics{};
    std::array<f32, kProfilerHistorySize>   m_cpuHistoryMs{};
    std::array<f32, kProfilerHistorySize>   m_gpuHistoryMs{};
    usize                                   m_historyWriteIndex = 0U;
    f32                                     m_smoothedCpuMs     = 0.0f;
    f32                                     m_smoothedFps       = 0.0f;
    f32                                     m_cpuPlotCeilingMs  = 16.6f;
    f32                                     m_gpuPlotCeilingMs  = 16.6f;
    bool                                    m_hasSmoothedSample = false;
    f32                                     m_elapsedSeconds    = 0.0f;
};

} // namespace ixion
