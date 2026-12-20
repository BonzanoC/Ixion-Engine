#pragma once

#include <ixion/core/Capabilities.h>
#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/engine/AssetLoader.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshData.h>
#include <ixion/engine/MeshletData.h>
#include <ixion/engine/PakArchive.h>
#include <ixion/engine/Scene.h>
#include <ixion/render/BindlessMaterialRegistry.h>
#include <ixion/render/ClusteredLightSystem.h>
#include <ixion/render/ForwardPlusPass.h>
#include <ixion/render/GpuCullingSystem.h>
#include <ixion/render/HiZPyramidPass.h>
#include <ixion/render/IblBuilder.h>
#include <ixion/render/PostProcessPass.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/ShadowMapPass.h>
#include <ixion/rhi/IRhiCommandList.h>
#include <ixion/rhi/IRhiDevice.h>
#include <ixion/rhi/IRhiSwapchain.h>

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ixion {

struct ForwardPlusShaderBytecode {
    std::span<const u32> clusterBuild{};
    std::span<const u32> clusterCull{};
    std::span<const u32> depthPrepassVert{};
    std::span<const u32> forwardPlusVert{};
    std::span<const u32> forwardPlusFrag{};
    std::span<const u32> forwardPlusBindlessVert{};
    std::span<const u32> forwardPlusBindlessFrag{};
    std::span<const u32> iblBrdfLut{};
    std::span<const u32> iblEquirectToCube{};
    std::span<const u32> iblIrradiance{};
    std::span<const u32> iblPrefilter{};
    std::span<const u32> shadowDepthVert{};
    std::span<const u32> bloomDownsample{};
    std::span<const u32> bloomUpsample{};
    std::span<const u32> tonemapVert{};
    std::span<const u32> tonemapFrag{};
    std::span<const u32> meshletTask{};
    std::span<const u32> meshletMesh{};
    std::span<const u32> meshletDepthMesh{};
    std::span<const u32> gpuCullMeshletsComp{};
    std::span<const u32> forwardPlusGpuDrivenVert{};
    std::span<const u32> depthPrepassGpuDrivenVert{};
    std::span<const u32> hiZDownsampleComp{};
    std::span<const u32> meshletIndirectTask{};
    std::span<const u32> meshletIndirectMesh{};
    std::span<const u32> meshletIndirectDepthMesh{};

    bool HasMeshShaders() const noexcept {
        return !meshletTask.empty() && !meshletMesh.empty() && !meshletDepthMesh.empty();
    }

    bool HasIndirectMeshShaders() const noexcept {
        return !meshletIndirectTask.empty() &&
               !meshletIndirectMesh.empty() &&
               !meshletIndirectDepthMesh.empty();
    }

    bool HasGpuDrivenShaders() const noexcept {
        return !gpuCullMeshletsComp.empty() &&
               !forwardPlusGpuDrivenVert.empty() &&
               !depthPrepassGpuDrivenVert.empty();
    }

    bool HasHiZShader() const noexcept {
        return !hiZDownsampleComp.empty();
    }

    bool IsValid() const noexcept {
        return !clusterBuild.empty() &&
               !clusterCull.empty() &&
               !depthPrepassVert.empty() &&
               !forwardPlusVert.empty() &&
               !forwardPlusFrag.empty() &&
               !forwardPlusBindlessVert.empty() &&
               !forwardPlusBindlessFrag.empty() &&
               !iblBrdfLut.empty() &&
               !iblEquirectToCube.empty() &&
               !iblIrradiance.empty() &&
               !iblPrefilter.empty() &&
               !shadowDepthVert.empty() &&
               !bloomDownsample.empty() &&
               !bloomUpsample.empty() &&
               !tonemapVert.empty() &&
               !tonemapFrag.empty();
    }
};

struct ForwardPlusShaderStorage {
    std::vector<u32> clusterBuild{};
    std::vector<u32> clusterCull{};
    std::vector<u32> depthPrepassVert{};
    std::vector<u32> forwardPlusVert{};
    std::vector<u32> forwardPlusFrag{};
    std::vector<u32> forwardPlusBindlessVert{};
    std::vector<u32> forwardPlusBindlessFrag{};
    std::vector<u32> iblBrdfLut{};
    std::vector<u32> iblEquirectToCube{};
    std::vector<u32> iblIrradiance{};
    std::vector<u32> iblPrefilter{};
    std::vector<u32> shadowDepthVert{};
    std::vector<u32> bloomDownsample{};
    std::vector<u32> bloomUpsample{};
    std::vector<u32> tonemapVert{};
    std::vector<u32> tonemapFrag{};
    std::vector<u32> meshletTask{};
    std::vector<u32> meshletMesh{};
    std::vector<u32> meshletDepthMesh{};
    std::vector<u32> gpuCullMeshletsComp{};
    std::vector<u32> forwardPlusGpuDrivenVert{};
    std::vector<u32> depthPrepassGpuDrivenVert{};
    std::vector<u32> hiZDownsampleComp{};
    std::vector<u32> meshletIndirectTask{};
    std::vector<u32> meshletIndirectMesh{};
    std::vector<u32> meshletIndirectDepthMesh{};

    ForwardPlusShaderBytecode View() const noexcept {
        return ForwardPlusShaderBytecode{
            clusterBuild,
            clusterCull,
            depthPrepassVert,
            forwardPlusVert,
            forwardPlusFrag,
            forwardPlusBindlessVert,
            forwardPlusBindlessFrag,
            iblBrdfLut,
            iblEquirectToCube,
            iblIrradiance,
            iblPrefilter,
            shadowDepthVert,
            bloomDownsample,
            bloomUpsample,
            tonemapVert,
            tonemapFrag,
            meshletTask,
            meshletMesh,
            meshletDepthMesh,
            gpuCullMeshletsComp,
            forwardPlusGpuDrivenVert,
            depthPrepassGpuDrivenVert,
            hiZDownsampleComp,
            meshletIndirectTask,
            meshletIndirectMesh,
            meshletIndirectDepthMesh
        };
    }

    bool HasMeshShaders() const noexcept { return View().HasMeshShaders(); }
    bool HasIndirectMeshShaders() const noexcept { return View().HasIndirectMeshShaders(); }
    bool HasGpuDrivenShaders() const noexcept { return View().HasGpuDrivenShaders(); }
    bool HasHiZShader() const noexcept { return View().HasHiZShader(); }
    bool IsValid() const noexcept { return View().IsValid(); }
};

bool LoadForwardPlusShadersFromDirectory(const std::filesystem::path& shaderDir,
                                         ForwardPlusShaderStorage& outStorage,
                                         std::string* outError = nullptr) noexcept;

RhiFormat ToRhiFormat(IxTexPixelFormat format) noexcept;

enum class ProceduralTextureKind : u8 {
    None = 0,
    Checkerboard
};

enum class GeometryPipelinePath : u8 {
    Auto = 0,
    PrimaryVertex,
    OpportunisticMeshShader,
    PrimaryVertexGpuDriven,
    OpportunisticMeshShaderIndirect
};

const char* ToString(GeometryPipelinePath path) noexcept;

struct ForwardPlusRendererConfig {
    u32                 width                     = 1280U;
    u32                 height                    = 720U;
    RhiFormat           outputFormat              = RhiFormat::BGRA8_SRGB;
    TierPolicy          tierPolicy{};
    u32                 maxMaterials              = kMaxBindlessMaterials;
    u32                 bloomMipCount             = 5U;
    IblBuildDesc        iblDesc{};
    bool                enableGpuTimestamps       = true;
    bool                enableMeshletOptimization = true;
    MeshOptimizeOptions meshOptimizeOptions{};
    u32                 maxGpuCullInstances       = 0U; // 0 = automatic by TierPolicy (Tier2: 8192, Tier1/0: 4096)
    u32                 maxGpuCullDrawsPerBucket  = 0U; // 0 = automatic by TierPolicy (Tier2: 131072, Tier1/0: 32768)
};

struct ForwardPlusFrameConfig {
    ForwardPlusDebugMode debugMode            = ForwardPlusDebugMode::Pbr;
    ShadowSettings       shadows{};
    PostProcessSettings  postProcess{};
    Vec3                 fallbackSunDirection{0.4f, 0.8f, 0.4f};
    Vec3                 fallbackSunColor{1.0f, 0.97f, 0.92f};
    f32                  fallbackSunIntensity = 3.0f;
    f32                  ambientStrength      = 0.08f;
    f32                  iblIntensity         = 1.0f;
    bool                 enableIbl            = true;
    bool                 enableDepthPrepass   = true;
    bool                 enableFrustumCulling = true;
    f32                  timeSeconds          = 0.0f;
    RhiClearColor        clearColor{0.02f, 0.025f, 0.035f, 1.0f};
    bool                 wireframe            = false;
    bool                 enableLodSelection   = true;
    i32                  forcedLod            = -1;   // -1 = automatic; 0..3 = force clamped to mesh max LOD
    f32                  lodMaxPixelError     = 1.5f;
    f32                  lodHysteresis        = 0.15f;
    bool                 enableMeshletCulling  = true; // CPU (Primary), GPU Compute (GpuDriven) or Task Shader (Mesh Shader)
    GeometryPipelinePath geometryPath          = GeometryPipelinePath::Auto;
    bool                 forceIndirectFallback = false; // Force DrawIndexedIndirect instead of DrawIndexedIndirectCount
    bool                 enableHiZCulling      = false;
    bool                 enableTwoPhaseHiZ     = true;
    bool                 freezeCullingCamera   = false;
};

struct ForwardPlusFrameMetrics {
    u32                                submittedMeshes             = 0U;
    u32                                culledMeshes                = 0U;
    u32                                shadowCasters               = 0U;
    u32                                activeLocalLights           = 0U;
    u32                                executedGraphPasses         = 0U;
    u32                                culledGraphPasses           = 0U;
    u32                                totalMeshlets               = 0U;
    u32                                visibleMeshlets             = 0U;
    u32                                culledMeshlets              = 0U;
    u32                                submittedMeshletDraws       = 0U;
    bool                               meshShaderPathActive        = false;
    u32                                submittedMeshTaskDispatches = 0U;
    bool                               gpuDrivenPathActive                 = false;
    u32                                submittedIndirectDraws              = 0U;
    bool                               indirectMeshShaderPathActive        = false;
    u32                                submittedIndirectMeshTaskDispatches = 0U;
    bool                               hiZCullingActive                    = false;
    bool                               hiZTwoPhaseActive           = false;
    bool                               cullingCameraFrozen         = false;
    u32                                hiZCulledMeshlets           = 0U;
    u32                                hiZDisoccludedMeshlets      = 0U;
    GpuCullStats                       gpuCullStats{};
    std::array<u32, kMaxMeshLodLevels> lodEntityCounts{};
    f64                                totalGpuTimeMs              = 0.0;
    std::vector<RgPassTiming>          passTimings{};
};

struct GltfUploadResult {
    u32  uploadedMeshes       = 0U;
    u32  uploadedMaterials    = 0U;
    u32  uploadedTextures     = 0U;
    bool success              = false;
    u32  uploadedMeshV2Count  = 0U;
    u32  uploadedLodCount     = 0U;
    u32  uploadedMeshletCount = 0U;
};

class ForwardPlusRenderer {
public:
    ForwardPlusRenderer() = default;
    ~ForwardPlusRenderer();

    ForwardPlusRenderer(const ForwardPlusRenderer&)            = delete;
    ForwardPlusRenderer& operator=(const ForwardPlusRenderer&) = delete;
    ForwardPlusRenderer(ForwardPlusRenderer&&)                 = delete;
    ForwardPlusRenderer& operator=(ForwardPlusRenderer&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    const ForwardPlusRendererConfig& config,
                    const ForwardPlusShaderBytecode& shaders) noexcept;

    void Shutdown() noexcept;

    bool OnResize(u32 newWidth, u32 newHeight) noexcept;

    u32 RegisterMesh(const MeshData& mesh) noexcept;
    u32 RegisterOptimizedMesh(const OptimizedMeshData& optimizedMesh) noexcept;
    u32 RegisterBakedMesh(const BakedMeshView& meshView) noexcept;

    u32 RegisterTexture(const ImageData& image,
                        RhiFormat format,
                        const char* debugName = nullptr) noexcept;

    u32 RegisterBakedTexture(const BakedTextureView& texView,
                             const TierPolicy& policy,
                             const char* debugName = nullptr,
                             u32* outAppliedMipSkip = nullptr) noexcept;

    u32 RegisterMaterial(const MaterialData& material,
                         u32 baseColorSlot = BindlessMaterialRegistry::kDefaultWhiteSlot,
                         u32 normalSlot    = BindlessMaterialRegistry::kDefaultFlatNormalSlot,
                         u32 mrSlot        = BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
                         u32 emissiveSlot  = BindlessMaterialRegistry::kDefaultWhiteSlot,
                         u32 occlusionSlot = BindlessMaterialRegistry::kDefaultWhiteSlot) noexcept;

    const MaterialData*   GetMaterialData(u32 materialAssetId) const noexcept;
    bool                  UpdateMaterial(u32 materialAssetId, const MaterialData& material) noexcept;
    bool                  SetMaterialProceduralTexture(u32 materialAssetId, ProceduralTextureKind kind) noexcept;
    ProceduralTextureKind GetMaterialProceduralTexture(u32 materialAssetId) const noexcept;

    GltfUploadResult UploadGltfSceneAssets(const GltfSceneData& gltfScene) noexcept;
    GltfUploadResult UploadBakedPakScene(const PakArchive& pak,
                                         const TierPolicy& policy,
                                         u32* outTotalMipSkips = nullptr) noexcept;

    bool SetEnvironmentHdr(const HdrImageData& hdrImage) noexcept;

    bool RenderToSwapchain(IRhiCommandList& cmd,
                           IRhiSwapchain& swapchain,
                           u32 swapchainImageIndex,
                           const Scene& scene,
                           const Camera& camera,
                           const ForwardPlusFrameConfig& config) noexcept;

    bool RenderToTexture(IRhiCommandList& cmd,
                         u32 frameIndex,
                         RhiTextureHandle targetColor,
                         const RhiTextureDesc& targetDesc,
                         RhiTextureLayout initialLayout,
                         RhiTextureLayout finalLayout,
                         const Scene& scene,
                         const Camera& camera,
                         const ForwardPlusFrameConfig& config) noexcept;

    bool CollectFrameMetrics(u32 completedFrameIndex,
                             ForwardPlusFrameMetrics& outMetrics) noexcept;

    bool              IsInitialized() const noexcept { return m_initialized; }
    bool              SupportsWireframe() const noexcept { return m_forwardPlusPass.SupportsWireframe(); }
    bool              SupportsMeshShaderPath() const noexcept;
    bool              SupportsIndirectMeshShaderPath() const noexcept;
    bool              SupportsGpuDrivenPath() const noexcept;
    bool              SupportsHiZCulling() const noexcept;
    void              InvalidateHiZHistory() noexcept;
    bool              ReadbackLatestGpuCullStats(GpuCullStats& outStats) const noexcept;
    u32               GetWidth() const noexcept { return m_width; }
    u32               GetHeight() const noexcept { return m_height; }
    u32               GetMeshCount() const noexcept { return static_cast<u32>(m_meshes.size()); }
    u32               GetMeshLodCount(u32 meshAssetId) const noexcept;
    u32               GetMeshTotalMeshletCount(u32 meshAssetId) const noexcept;
    u32               GetMeshLodMeshletCount(u32 meshAssetId, u32 lodIndex) const noexcept;
    u32               GetMaterialCount() const noexcept { return m_materials.GetRegisteredMaterialCount(); }
    u32               GetTextureCount() const noexcept { return m_materials.GetRegisteredTextureCount(); }
    const TierPolicy& GetTierPolicy() const noexcept { return m_tierPolicy; }

private:
    struct GpuMeshLodEntry {
        u32 expandedIndexOffset = 0U;
        u32 expandedIndexCount  = 0U;
        u32 meshletOffset       = 0U;
        u32 meshletCount        = 0U;
        u32 globalMeshletOffset = 0U;
        u32 globalMeshletCount  = 0U;
        f32 screenError         = 0.0f;
    };

    struct GpuMeshletEntry {
        u32  expandedIndexOffset = 0U;
        u32  expandedIndexCount  = 0U;
        Vec4 boundingSphere{0.0f, 0.0f, 0.0f, 0.0f};
        Vec4 coneApexAndCutoff{0.0f, 0.0f, 0.0f, 1.0f};
        Vec4 coneAxisAndPad{0.0f, 0.0f, 0.0f, 0.0f};
    };

    struct GpuMeshEntry {
        RhiBufferHandle              vertexBuffer{};
        RhiBufferHandle              indexBuffer{};
        RhiBufferHandle              meshletBuffer{};
        RhiBufferHandle              meshletVertexBuffer{};
        RhiBufferHandle              meshletTriangleBuffer{};
        u32                          indexCount                        = 0U;
        u32                          globalVertexBaseOffset            = 0U;
        u32                          globalMeshletBaseOffset           = 0U;
        u32                          globalMeshletVertexBaseOffset     = 0U;
        u32                          globalMeshletTriangleBaseByteOffset = 0U;
        AABB                         localBounds{};
        Vec4                         boundingSphere{0.0f, 0.0f, 0.0f, 0.0f};
        std::vector<GpuMeshLodEntry> lods{};
        std::vector<GpuMeshletEntry> meshlets{};
        OptimizedMeshData            lodQueryProxy{}; // Stores only lods[] for zero-alloc SelectMeshLodByProjectedError
    };

    struct FrameCpuStats {
        u32                                submittedMeshes       = 0U;
        u32                                culledMeshes          = 0U;
        u32                                shadowCasters         = 0U;
        u32                                activeLocalLights     = 0U;
        u32                                executedGraphPasses   = 0U;
        u32                                culledGraphPasses     = 0U;
        u32                                totalMeshlets         = 0U;
        u32                                visibleMeshlets       = 0U;
        u32                                culledMeshlets        = 0U;
        u32                                submittedMeshletDraws       = 0U;
        bool                               meshShaderPathActive        = false;
        u32                                submittedMeshTaskDispatches = 0U;
        bool                               gpuDrivenPathActive                 = false;
        u32                                submittedIndirectDraws              = 0U;
        bool                               indirectMeshShaderPathActive        = false;
        u32                                submittedIndirectMeshTaskDispatches = 0U;
        bool                               hiZCullingActive                    = false;
        bool                               hiZTwoPhaseActive           = false;
        bool                               cullingCameraFrozen         = false;
        u32                                hiZCulledMeshlets           = 0U;
        u32                                hiZDisoccludedMeshlets      = 0U;
        GpuCullStats                       gpuCullStats{};
        std::array<u32, kMaxMeshLodLevels> lodEntityCounts{};
    };

    struct EntityLodCacheEntry {
        u32 lod       = 0U;
        u64 lastFrame = 0ULL;
    };

    struct TargetBinding {
        bool             isSwapchain         = false;
        IRhiSwapchain*   swapchain           = nullptr;
        u32              swapchainImageIndex = 0U;
        RhiTextureHandle texture{};
        RhiTextureDesc   textureDesc{};
        RhiTextureLayout initialLayout       = RhiTextureLayout::Undefined;
        RhiTextureLayout finalLayout         = RhiTextureLayout::Undefined;
    };

    bool CreateHdrTargets() noexcept;
    void DestroyHdrTargets() noexcept;
    void DestroyMeshShaderBuffers() noexcept;
    bool FlushGlobalGeometryPool() noexcept;
    bool EnsureMeshShaderBuffersReady(u32 slot, u32 requiredObjectCount) noexcept;
    void AppendMeshletsToGlobalPool(std::span<const Vertex3D> vertices,
                                    std::span<const MeshletDescriptor> meshlets,
                                    std::span<const u32> meshletVertices,
                                    std::span<const u8> meshletTriangles,
                                    u32& outVertexBase,
                                    u32& outMeshletBase,
                                    u32& outMeshletVertexBase,
                                    u32& outMeshletTriangleBaseByte);
    void AppendRawFallbackToGlobalPool(std::span<const Vertex3D> vertices,
                                       std::span<const u32> indices,
                                       const Vec4& boundingSphere,
                                       u32& outVertexBase,
                                       u32& outMeshletBase,
                                       u32& outMeshletCount,
                                       u32& outMeshletVertexBase,
                                       u32& outMeshletTriangleBaseByte);

    bool RenderFrameInternal(IRhiCommandList& cmd,
                             u32 frameIndex,
                             const TargetBinding& target,
                             const Scene& scene,
                             const Camera& camera,
                             const ForwardPlusFrameConfig& config) noexcept;

    IRhiDevice*  m_device              = nullptr;
    bool         m_initialized         = false;
    u32          m_width               = 0U;
    u32          m_height              = 0U;
    RhiFormat    m_outputFormat        = RhiFormat::BGRA8_SRGB;
    TierPolicy   m_tierPolicy{};
    IblBuildDesc m_iblDesc{};
    bool                m_enableGpuTimestamps       = true;
    bool                m_enableMeshletOptimization = true;
    MeshOptimizeOptions m_meshOptimizeOptions{};
    bool                m_lastIblEnabled            = true;
    f32                 m_lastIblIntensity          = 1.0f;
    u64                 m_frameCounter              = 0ULL;

    std::unique_ptr<RenderGraph> m_renderGraph{};
    ClusteredLightSystem         m_clusterSystem{};
    BindlessMaterialRegistry     m_materials{};
    ShadowMapPass                m_shadowPass{};
    ForwardPlusPass              m_forwardPlusPass{};
    GpuCullingSystem             m_gpuCulling{};
    HiZPyramidPass               m_hiZPass{};
    PostProcessPass              m_postProcess{};
    IblResources                 m_iblResources{};

    // Cached IBL compute shader bytecode for runtime SetEnvironmentHdr()
    std::vector<u32> m_iblBrdfSpirv{};
    std::vector<u32> m_iblEquirectSpirv{};
    std::vector<u32> m_iblIrradianceSpirv{};
    std::vector<u32> m_iblPrefilterSpirv{};

    // Per-frame-in-flight HDR targets (imported in RenderGraph so descriptor sets never mutate in flight)
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_hdrColor{};
    std::array<FrameCpuStats, kRgMaxFramesInFlight>    m_frameCpuStats{};

    struct RegisteredMaterialRecord {
        MaterialData          data{};
        u32                   baseColorSlot     = BindlessMaterialRegistry::kDefaultWhiteSlot;
        u32                   normalSlot        = BindlessMaterialRegistry::kDefaultFlatNormalSlot;
        u32                   mrSlot            = BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot;
        u32                   emissiveSlot      = BindlessMaterialRegistry::kDefaultWhiteSlot;
        u32                   occlusionSlot     = BindlessMaterialRegistry::kDefaultWhiteSlot;
        ProceduralTextureKind proceduralTexture = ProceduralTextureKind::None;
    };

    std::vector<GpuMeshEntry>                      m_meshes{};
    std::vector<RegisteredMaterialRecord>          m_materialRecords{};
    std::unordered_map<u32, EntityLodCacheEntry>   m_entityLodCache{};

    // Unified global geometry pool shared by PrimaryVertexGpuDriven and OpportunisticMeshShader
    std::vector<Vertex3D>          m_globalVertices{};
    std::vector<u32>               m_globalIndices{};
    std::vector<MeshletDescriptor> m_globalMeshlets{};
    std::vector<u32>               m_globalMeshletFirstIndices{};
    std::vector<GpuCullMeshInfo>   m_globalMeshInfos{};
    std::vector<u32>               m_globalMeshletVertices{};
    std::vector<u32>               m_globalMeshletTrianglesU32{};
    RhiBufferHandle                m_globalVertexBuffer{};
    RhiBufferHandle                m_globalIndexBuffer{};
    RhiBufferHandle                m_globalMeshletBuffer{};
    RhiBufferHandle                m_globalMeshletFirstIndexBuffer{};
    RhiBufferHandle                m_globalMeshInfoBuffer{};
    RhiBufferHandle                m_globalMeshletVertexBuffer{};
    RhiBufferHandle                m_globalMeshletTriangleBuffer{};
    usize                          m_globalVertexBufferBytes          = 0U;
    usize                          m_globalIndexBufferBytes           = 0U;
    usize                          m_globalMeshletBufferBytes         = 0U;
    usize                          m_globalMeshletFirstIndexBytes     = 0U;
    usize                          m_globalMeshInfoBufferBytes        = 0U;
    usize                          m_globalMeshletVertexBufferBytes   = 0U;
    usize                          m_globalMeshletTriangleBufferBytes = 0U;
    bool                           m_globalGeometryDirty              = false;
    bool                           m_indirectMeshGeometryBound        = false;

    std::array<RhiBufferHandle, kRgMaxFramesInFlight> m_meshFrameObjectBuffers{};
    std::array<u32, kRgMaxFramesInFlight>             m_meshFrameObjectCapacities{};
    std::array<bool, kRgMaxFramesInFlight>            m_meshGeometryBindingNeedsUpdate{};
    std::array<bool, kRgMaxFramesInFlight>            m_gpuDrivenSlotSubmitted{};
    std::array<bool, kRgMaxFramesInFlight>            m_gpuDrivenPhase2Submitted{};
    GpuCullStats                                      m_latestGpuCullStats{};
    u32                                               m_lastGpuDrivenSlot          = 0U;
    bool                                              m_hasGpuDrivenFrameSubmitted = false;

    // Hi-Z temporal matrix history & Freeze Culling Camera snapshot
    std::array<Mat4, kRgMaxFramesInFlight>            m_hiZSlotView{Mat4{1.0f}, Mat4{1.0f}};
    std::array<Mat4, kRgMaxFramesInFlight>            m_hiZSlotProj{Mat4{1.0f}, Mat4{1.0f}};
    Mat4                                              m_prevCullView{1.0f};
    Mat4                                              m_prevCullProj{1.0f};
    bool                                              m_hasPrevCullMatrix          = false;
    u32                                               m_lastBuiltHiZSlot           = 0U;
    bool                                              m_hasBuiltHiZSlot            = false;
    bool                                              m_cullCameraFrozen           = false;
    Camera                                            m_frozenCullCamera{};
    Frustum                                           m_frozenCullFrustum{};

    // Reusable per-frame scratch vectors (zero heap allocations in steady state)
    std::vector<GpuLightData>                      m_localLightsScratch{};
    std::vector<ForwardPlusBindlessDrawItem>       m_drawItemsScratch{};
    std::vector<ShadowDrawItem>                    m_shadowItemsScratch{};
    std::vector<GpuMeshShaderDrawObject>           m_meshObjectsScratch{};
    std::vector<ForwardPlusMeshShaderDispatchItem> m_meshDispatchScratch{};
    std::vector<GpuCullInstance>                   m_gpuCullInstancesScratch{};
    std::vector<u8>                                m_meshFrameUploadStaging{};
};

} // namespace ixion
