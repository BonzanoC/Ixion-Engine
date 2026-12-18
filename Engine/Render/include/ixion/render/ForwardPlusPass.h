#pragma once

#include <ixion/engine/Material.h>
#include <ixion/engine/MeshData.h>
#include <ixion/render/BindlessMaterialRegistry.h>
#include <ixion/render/ClusteredLightSystem.h>
#include <ixion/render/IblBuilder.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/ShadowMapPass.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <cstddef>
#include <span>
#include <type_traits>
#include <vector>

namespace ixion {

struct ForwardPlusDrawItem {
    RhiBufferHandle        vertexBuffer{};
    RhiBufferHandle        indexBuffer{};
    u32                    indexCount    = 0U;
    bool                   useU16Indices = false;
    RhiDescriptorSetHandle materialSet{};
    ObjectPushConstants    pushConstants{};
    bool                   doubleSided   = false;
};

struct ForwardPlusBindlessDrawItem {
    ObjectPushConstants pushConstants{};
    RhiBufferHandle     vertexBuffer{};
    RhiBufferHandle     indexBuffer{};
    u32                 indexCount    = 0U;
    u32                 firstIndex    = 0U;
    u32                 materialId    = 0U;
    bool                useU16Indices = false;
    bool                doubleSided   = false;
    u8                  padding[2]{};
};

// Frame header at offset 0 of Set 0 binding 5 (MeshShaderFrameAndObjectsSSBO), 128 B std430.
struct alignas(16) GpuMeshShaderFrameHeader {
    Vec4 frustumPlanes[6]{};
    Vec4 cameraPositionAndFlags{}; // xyz = world camera pos, w = unused
    u32  enableFrustumCull = 1U;
    u32  enableConeCull    = 1U;
    u32  objectCount       = 0U;
    u32  pad0              = 0U;
};

static_assert(std::is_standard_layout_v<GpuMeshShaderFrameHeader>,
              "GpuMeshShaderFrameHeader must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuMeshShaderFrameHeader>,
              "GpuMeshShaderFrameHeader must be trivially copyable");
static_assert(sizeof(GpuMeshShaderFrameHeader) == 128 && alignof(GpuMeshShaderFrameHeader) == 16,
              "Unexpected GpuMeshShaderFrameHeader ABI layout");

// Per-visible-entity descriptor following GpuMeshShaderFrameHeader in binding 5, 160 B std430.
struct alignas(16) GpuMeshShaderDrawObject {
    Mat4 model{1.0f};
    Mat4 normalMatrix{1.0f}; // normalMatrix[3][3] carries worldScale (maxScale)
    u32  materialId                    = 0U;
    u32  lodLevel                      = 0U;
    u32  meshletOffset                 = 0U;
    u32  meshletCount                  = 0U;
    u32  vertexBaseOffset              = 0U;
    u32  meshletVertexBaseOffset       = 0U;
    u32  meshletTriangleBaseByteOffset = 0U;
    u32  cullFlags                     = 0U; // bit 0 = allow backface cone cull, bit 1 = doubleSided
};

static_assert(std::is_standard_layout_v<GpuMeshShaderDrawObject>,
              "GpuMeshShaderDrawObject must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuMeshShaderDrawObject>,
              "GpuMeshShaderDrawObject must be trivially copyable");
static_assert(sizeof(GpuMeshShaderDrawObject) == 160 && alignof(GpuMeshShaderDrawObject) == 16,
              "Unexpected GpuMeshShaderDrawObject ABI layout");
static_assert(offsetof(GpuMeshShaderDrawObject, materialId) == 128,
              "GpuMeshShaderDrawObject::materialId must be at offset 128");

// Push constants for Task/Mesh pipelines (16 B, Task | Mesh).
struct MeshShaderPushConstants {
    u32 drawObjectIndex = 0U;
    u32 pad0            = 0U;
    u32 pad1            = 0U;
    u32 pad2            = 0U;
};

static_assert(std::is_standard_layout_v<MeshShaderPushConstants>,
              "MeshShaderPushConstants must be standard-layout");
static_assert(std::is_trivially_copyable_v<MeshShaderPushConstants>,
              "MeshShaderPushConstants must be trivially copyable");
static_assert(sizeof(MeshShaderPushConstants) == 16 && alignof(MeshShaderPushConstants) == 4,
              "Unexpected MeshShaderPushConstants ABI layout");

struct ForwardPlusMeshShaderDispatchItem {
    u32  drawObjectIndex = 0U;
    u32  meshletCount    = 0U;
    bool doubleSided     = false;
    u8   padding[3]{};
};

struct ForwardPlusMeshShaderGeometryHandles {
    RgBufferHandle frameObjects{};
    RgBufferHandle globalVertices{};
    RgBufferHandle globalMeshlets{};
    RgBufferHandle globalMeshletVertices{};
    RgBufferHandle globalMeshletTriangles{};

    bool IsValid() const noexcept {
        return frameObjects.IsValid() &&
               globalVertices.IsValid() &&
               globalMeshlets.IsValid() &&
               globalMeshletVertices.IsValid() &&
               globalMeshletTriangles.IsValid();
    }
};

// Packs materialId, lodLevel, and meshletId into the unused column-3 slots of normalMatrix (128 B push constants).
ObjectPushConstants PackObjectPushConstants(const Mat4& model,
                                            const Mat4& normalMatrix,
                                            u32 materialId,
                                            u32 lodLevel = 0U,
                                            u32 meshletId = 0U) noexcept;

class ForwardPlusPass {
public:
    ForwardPlusPass() = default;
    ~ForwardPlusPass();

    ForwardPlusPass(const ForwardPlusPass&)            = delete;
    ForwardPlusPass& operator=(const ForwardPlusPass&) = delete;
    ForwardPlusPass(ForwardPlusPass&&)                 = delete;
    ForwardPlusPass& operator=(ForwardPlusPass&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    const ClusteredLightSystem& clusterSystem,
                    std::span<const u32> depthPrepassVertSpirv,
                    std::span<const u32> forwardVertSpirv,
                    std::span<const u32> forwardFragSpirv,
                    RhiFormat colorFormat = RhiFormat::RGBA16_FLOAT,
                    RhiFormat depthFormat = RhiFormat::D32_FLOAT) noexcept;

    bool InitializeBindlessIbl(RhiDescriptorSetLayoutHandle bindlessMaterialLayout,
                               std::span<const u32> bindlessVertSpirv,
                               std::span<const u32> bindlessFragSpirv,
                               RhiDescriptorSetLayoutHandle shadowSetLayout = {}) noexcept;

    bool InitializeMeshShaders(const ClusteredLightSystem& clusterSystem,
                               RhiDescriptorSetLayoutHandle bindlessMaterialLayout,
                               RhiDescriptorSetLayoutHandle shadowSetLayout,
                               std::span<const u32> meshletTaskSpirv,
                               std::span<const u32> meshletMeshSpirv,
                               std::span<const u32> meshletDepthMeshSpirv) noexcept;

    bool UpdateMeshShaderGeometryBindings(u32 frameIndex,
                                          RhiBufferHandle frameObjectsBuffer,
                                          RhiBufferHandle globalVertexBuffer,
                                          RhiBufferHandle globalMeshletBuffer,
                                          RhiBufferHandle globalMeshletVertexBuffer,
                                          RhiBufferHandle globalMeshletTriangleBuffer) noexcept;

    bool BindIblResources(const IblResources& ibl,
                          f32 intensity = 1.0f,
                          bool enabled = true) noexcept;

    void Shutdown() noexcept;

    bool AddToRenderGraph(RenderGraph& graph,
                          u32 frameIndex,
                          const SceneUniformData& sceneUbo,
                          const ClusteredPassHandles& clusterHandles,
                          RgTextureHandle hdrColorTarget,
                          RgTextureHandle depthTarget,
                          std::span<const ForwardPlusDrawItem> drawItems,
                          bool enableDepthPrepass,
                          RhiClearColor clearColor = {}) noexcept;

    bool AddBindlessToRenderGraph(RenderGraph& graph,
                                  u32 frameIndex,
                                  const SceneUniformData& sceneUbo,
                                  const ClusteredPassHandles& clusterHandles,
                                  const BindlessMaterialRegistry& materials,
                                  RgTextureHandle hdrColorTarget,
                                  RgTextureHandle depthTarget,
                                  std::span<const ForwardPlusBindlessDrawItem> drawItems,
                                  bool enableDepthPrepass,
                                  RhiClearColor clearColor = {},
                                  const ShadowMapPass* shadowPass = nullptr,
                                  RgTextureHandle shadowMapHandle = {},
                                  bool wireframe = false) noexcept;

    bool AddMeshShaderToRenderGraph(RenderGraph& graph,
                                    u32 frameIndex,
                                    const SceneUniformData& sceneUbo,
                                    const ClusteredPassHandles& clusterHandles,
                                    const BindlessMaterialRegistry& materials,
                                    const ForwardPlusMeshShaderGeometryHandles& geometryHandles,
                                    RgTextureHandle hdrColorTarget,
                                    RgTextureHandle depthTarget,
                                    std::span<const ForwardPlusMeshShaderDispatchItem> dispatchItems,
                                    bool enableDepthPrepass,
                                    RhiClearColor clearColor = {},
                                    const ShadowMapPass* shadowPass = nullptr,
                                    RgTextureHandle shadowMapHandle = {},
                                    bool wireframe = false) noexcept;

    bool IsInitialized() const noexcept { return m_initialized; }
    bool IsBindlessIblInitialized() const noexcept { return m_bindlessInitialized; }
    bool SupportsWireframe() const noexcept { return m_bindlessWireframePipeline.IsValid(); }
    bool SupportsMeshShaders() const noexcept { return m_meshShadersInitialized; }
    bool SupportsMeshWireframe() const noexcept { return m_meshWireframePipeline.IsValid(); }

    RhiDescriptorSetLayoutHandle GetSceneSetLayout() const noexcept { return m_sceneSetLayout; }
    RhiDescriptorSetLayoutHandle GetMaterialSetLayout() const noexcept { return m_materialSetLayout; }
    RhiDescriptorSetLayoutHandle GetIblSetLayout() const noexcept { return m_iblSetLayout; }

private:
    IRhiDevice* m_device              = nullptr;
    bool        m_initialized            = false;
    bool        m_bindlessInitialized    = false;
    bool        m_meshShadersInitialized = false;
    bool        m_iblBound               = false;
    RhiFormat   m_colorFormat            = RhiFormat::RGBA16_FLOAT;
    RhiFormat   m_depthFormat            = RhiFormat::D32_FLOAT;

    RhiShaderHandle m_depthPrepassVertShader{};
    RhiShaderHandle m_forwardVertShader{};
    RhiShaderHandle m_forwardFragShader{};
    RhiShaderHandle m_bindlessVertShader{};
    RhiShaderHandle m_bindlessFragShader{};
    RhiShaderHandle m_meshletTaskShader{};
    RhiShaderHandle m_meshletMeshShader{};
    RhiShaderHandle m_meshletDepthMeshShader{};

    RhiDescriptorSetLayoutHandle m_sceneSetLayout{};
    RhiDescriptorSetLayoutHandle m_meshSceneSetLayout{};
    RhiDescriptorSetLayoutHandle m_materialSetLayout{};
    RhiDescriptorSetLayoutHandle m_iblSetLayout{};

    RhiPipelineHandle m_depthPrepassPipeline{};
    RhiPipelineHandle m_depthPrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_opaquePrepassPipeline{};
    RhiPipelineHandle m_opaquePrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_opaqueDirectPipeline{};
    RhiPipelineHandle m_opaqueDirectDoubleSidedPipeline{};

    RhiPipelineHandle m_bindlessPrepassPipeline{};
    RhiPipelineHandle m_bindlessPrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_bindlessDirectPipeline{};
    RhiPipelineHandle m_bindlessDirectDoubleSidedPipeline{};
    RhiPipelineHandle m_bindlessWireframePipeline{};

    RhiPipelineHandle m_meshDepthPrepassPipeline{};
    RhiPipelineHandle m_meshDepthPrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_meshOpaquePrepassPipeline{};
    RhiPipelineHandle m_meshOpaquePrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_meshOpaqueDirectPipeline{};
    RhiPipelineHandle m_meshOpaqueDirectDoubleSidedPipeline{};
    RhiPipelineHandle m_meshWireframePipeline{};

    RhiBufferHandle        m_iblParamsUbo{};
    RhiDescriptorSetHandle m_iblDescriptorSet{};

    // Fallback Set 3 (disabled CSM) for M5-5 callers or frames without ShadowMapPass
    RhiDescriptorSetLayoutHandle m_ownedFallbackShadowLayout{};
    RhiTextureHandle             m_fallbackShadowMap{};
    RhiSamplerHandle             m_fallbackShadowSampler{};
    RhiBufferHandle              m_fallbackShadowUbo{};
    RhiDescriptorSetHandle       m_fallbackShadowSet{};

    std::array<RhiBufferHandle, kRgMaxFramesInFlight>                                m_sceneUbo{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight>                         m_sceneSets{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight>                         m_meshSceneSets{};
    std::array<std::vector<ForwardPlusDrawItem>, kRgMaxFramesInFlight>               m_frameDrawItems{};
    std::array<std::vector<ForwardPlusBindlessDrawItem>, kRgMaxFramesInFlight>       m_frameBindlessDrawItems{};
    std::array<std::vector<ForwardPlusMeshShaderDispatchItem>, kRgMaxFramesInFlight> m_frameMeshDispatchItems{};
};

} // namespace ixion
