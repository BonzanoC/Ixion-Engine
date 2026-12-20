#pragma once

#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <cstddef>
#include <span>
#include <type_traits>

namespace ixion {

namespace GpuCullFlags {
inline constexpr u32 None                  = 0U;
inline constexpr u32 EnableFrustumCulling  = 1U << 0;
inline constexpr u32 EnableLodSelection    = 1U << 1;
inline constexpr u32 EnableMeshletCulling  = 1U << 2;
inline constexpr u32 EnableConeCulling     = 1U << 3;
inline constexpr u32 EnableHiZCulling      = 1U << 4;
inline constexpr u32 HiZPhase2Disocclusion = 1U << 5;
inline constexpr u32 HiZHasPrevPyramid     = 1U << 6;
} // namespace GpuCullFlags

namespace GpuCullInstanceFlags {
inline constexpr u32 None         = 0U;
inline constexpr u32 DoubleSided  = 1U << 0;
inline constexpr u32 UniformScale = 1U << 1;
} // namespace GpuCullInstanceFlags

// Set 0 binding 0 (std140 UBO, 416 B).
struct alignas(16) GpuCullParams {
    Vec4 frustumPlanes[6]{};                 // offsets 0..95 (same plane convention as meshlet_opportunistic.task)
    Vec4 cameraPosAndNear{0.0f, 0.0f, 0.0f, 0.1f}; // offset 96: xyz = cameraPos, w = zNear
    Vec4 lodParams{720.0f, 1.0f, 1.5f, 0.15f};     // offset 112: x = viewportH, y = 1/(2*tan(fovY*0.5)), z = maxErr, w = hyst
    u32  instanceCount     = 0U;             // offset 128
    u32  maxDrawsPerBucket = 0U;             // offset 132
    i32  forcedLod         = -1;             // offset 136
    u32  flags             = 0U;             // offset 140
    Mat4 hiZPrevView{1.0f};                  // offset 144
    Mat4 hiZPrevProj{1.0f};                  // offset 208
    Mat4 hiZCurrView{1.0f};                  // offset 272
    Mat4 hiZCurrProj{1.0f};                  // offset 336
    u32  hiZWidth          = 1U;             // offset 400
    u32  hiZHeight         = 1U;             // offset 404
    u32  hiZMipCount       = 1U;             // offset 408
    f32  hiZDepthBias      = 1e-5f;          // offset 412
};

static_assert(std::is_standard_layout_v<GpuCullParams>,
              "GpuCullParams must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuCullParams>,
              "GpuCullParams must be trivially copyable");
static_assert(sizeof(GpuCullParams) == 416 && alignof(GpuCullParams) == 16,
              "Unexpected GpuCullParams ABI layout");
static_assert(offsetof(GpuCullParams, cameraPosAndNear) == 96,
              "GpuCullParams::cameraPosAndNear must be at offset 96");
static_assert(offsetof(GpuCullParams, lodParams) == 112,
              "GpuCullParams::lodParams must be at offset 112");
static_assert(offsetof(GpuCullParams, instanceCount) == 128,
              "GpuCullParams::instanceCount must be at offset 128");
static_assert(offsetof(GpuCullParams, hiZPrevView) == 144,
              "GpuCullParams::hiZPrevView must be at offset 144");
static_assert(offsetof(GpuCullParams, hiZPrevProj) == 208,
              "GpuCullParams::hiZPrevProj must be at offset 208");
static_assert(offsetof(GpuCullParams, hiZCurrView) == 272,
              "GpuCullParams::hiZCurrView must be at offset 272");
static_assert(offsetof(GpuCullParams, hiZCurrProj) == 336,
              "GpuCullParams::hiZCurrProj must be at offset 336");
static_assert(offsetof(GpuCullParams, hiZWidth) == 400,
              "GpuCullParams::hiZWidth must be at offset 400");

// Set 0 binding 1 (compute) / Set 0 binding 5 (vertex), std430 SSBO, 160 B.
struct alignas(16) GpuCullInstance {
    Mat4 model{1.0f};                                 // offset 0
    Mat4 normalMatrix{1.0f};                          // offset 64
    Vec4 worldBoundsSphere{0.0f, 0.0f, 0.0f, 0.0f};   // offset 128: xyz = world center, w = world radius
    u32  meshIndex  = 0U;                             // offset 144
    u32  materialId = 0U;                             // offset 148
    u32  flags      = 0U;                             // offset 152 (GpuCullInstanceFlags)
    u32  prevLod    = 0xFFFFFFFFU;                    // offset 156 (0xFFFFFFFF = no previous LOD)
};

static_assert(std::is_standard_layout_v<GpuCullInstance>,
              "GpuCullInstance must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuCullInstance>,
              "GpuCullInstance must be trivially copyable");
static_assert(sizeof(GpuCullInstance) == 160 && alignof(GpuCullInstance) == 16,
              "Unexpected GpuCullInstance ABI layout");
static_assert(offsetof(GpuCullInstance, worldBoundsSphere) == 128,
              "GpuCullInstance::worldBoundsSphere must be at offset 128");
static_assert(offsetof(GpuCullInstance, meshIndex) == 144,
              "GpuCullInstance::meshIndex must be at offset 144");

// Set 0 binding 2 (compute) / Set 0 binding 7 (indirect mesh), std430 SSBO, 80 B.
struct alignas(16) GpuCullMeshInfo {
    u32  globalVertexOffset             = 0U;         // offset 0
    u32  lodCount                       = 0U;         // offset 4
    u32  globalMeshletVertexOffset      = 0U;         // offset 8
    u32  globalMeshletTriangleU32Offset = 0U;         // offset 12
    Vec4 localBoundingSphere{0.0f, 0.0f, 0.0f, 0.0f}; // offset 16
    u32  lodMeshletOffset[4]{0U, 0U, 0U, 0U};         // offset 32 (uvec4 in GLSL)
    u32  lodMeshletCount[4]{0U, 0U, 0U, 0U};          // offset 48 (uvec4 in GLSL)
    f32  lodScreenError[4]{0.0f, 0.0f, 0.0f, 0.0f};   // offset 64 (vec4 in GLSL)
};

static_assert(std::is_standard_layout_v<GpuCullMeshInfo>,
              "GpuCullMeshInfo must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuCullMeshInfo>,
              "GpuCullMeshInfo must be trivially copyable");
static_assert(sizeof(GpuCullMeshInfo) == 80 && alignof(GpuCullMeshInfo) == 16,
              "Unexpected GpuCullMeshInfo ABI layout");
static_assert(offsetof(GpuCullMeshInfo, globalMeshletVertexOffset) == 8,
              "GpuCullMeshInfo::globalMeshletVertexOffset must be at offset 8");
static_assert(offsetof(GpuCullMeshInfo, globalMeshletTriangleU32Offset) == 12,
              "GpuCullMeshInfo::globalMeshletTriangleU32Offset must be at offset 12");
static_assert(offsetof(GpuCullMeshInfo, localBoundingSphere) == 16,
              "GpuCullMeshInfo::localBoundingSphere must be at offset 16");
static_assert(offsetof(GpuCullMeshInfo, lodMeshletOffset) == 32,
              "GpuCullMeshInfo::lodMeshletOffset must be at offset 32");
static_assert(offsetof(GpuCullMeshInfo, lodMeshletCount) == 48,
              "GpuCullMeshInfo::lodMeshletCount must be at offset 48");
static_assert(offsetof(GpuCullMeshInfo, lodScreenError) == 64,
              "GpuCullMeshInfo::lodScreenError must be at offset 64");

// Set 0 binding 6 (compute + vertex), std430 SSBO, 16 B.
struct alignas(16) GpuVisibleDrawData {
    u32 instanceIndex = 0U;
    u32 materialId    = 0U;
    u32 lodLevel      = 0U;
    u32 meshletId     = 0U;
};

static_assert(std::is_standard_layout_v<GpuVisibleDrawData>,
              "GpuVisibleDrawData must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuVisibleDrawData>,
              "GpuVisibleDrawData must be trivially copyable");
static_assert(sizeof(GpuVisibleDrawData) == 16 && alignof(GpuVisibleDrawData) == 16,
              "Unexpected GpuVisibleDrawData ABI layout");

// Set 0 binding 7 (compute) + indirect count buffer, std430 SSBO, 64 B.
struct alignas(4) GpuCullStats {
    u32 singleSidedDrawCount       = 0U; // offset 0  (countBufferOffset = 0)
    u32 doubleSidedDrawCount       = 0U; // offset 4  (countBufferOffset = 4)
    u32 visibleInstanceCount       = 0U; // offset 8
    u32 frustumCulledInstanceCount = 0U; // offset 12
    u32 totalCandidateMeshlets     = 0U; // offset 16
    u32 visibleMeshletCount        = 0U; // offset 20
    u32 frustumCulledMeshletCount  = 0U; // offset 24
    u32 coneCulledMeshletCount     = 0U; // offset 28
    u32 hiZCulledMeshletCount      = 0U; // offset 32
    u32 overflowedDrawCount        = 0U; // offset 36
    u32 hiZDisoccludedMeshletCount = 0U; // offset 40
    u32 phase2DrawCount            = 0U; // offset 44
    u32 lodInstanceCounts[4]{0U, 0U, 0U, 0U}; // offsets 48..63
};

static_assert(std::is_standard_layout_v<GpuCullStats>,
              "GpuCullStats must be standard-layout");
static_assert(std::is_trivially_copyable_v<GpuCullStats>,
              "GpuCullStats must be trivially copyable");
static_assert(sizeof(GpuCullStats) == 64 && alignof(GpuCullStats) == 4,
              "Unexpected GpuCullStats ABI layout");
static_assert(offsetof(GpuCullStats, singleSidedDrawCount) == 0,
              "GpuCullStats::singleSidedDrawCount must be at offset 0");
static_assert(offsetof(GpuCullStats, doubleSidedDrawCount) == 4,
              "GpuCullStats::doubleSidedDrawCount must be at offset 4");
static_assert(offsetof(GpuCullStats, hiZDisoccludedMeshletCount) == 40,
              "GpuCullStats::hiZDisoccludedMeshletCount must be at offset 40");
static_assert(offsetof(GpuCullStats, phase2DrawCount) == 44,
              "GpuCullStats::phase2DrawCount must be at offset 44");
static_assert(offsetof(GpuCullStats, lodInstanceCounts) == 48,
              "GpuCullStats::lodInstanceCounts must be at offset 48");

struct GpuCullPassHandles {
    RgBufferHandle instanceBuffer{};
    RgBufferHandle indirectCommandBuffer{};
    RgBufferHandle visibleDrawBuffer{};
    RgBufferHandle countAndStatsBuffer{};
    RgBufferHandle meshTaskIndirectBuffer{}; // offset 0 = singleSided, offset 12 = doubleSided
    u32            maxDrawsPerBucket         = 0U;
    usize          singleSidedIndirectOffset = 0U;
    usize          doubleSidedIndirectOffset = 0U;
    usize          singleSidedCountOffset    = 0U;
    usize          doubleSidedCountOffset    = 4U;
    bool           useIndirectCount          = true;

    bool IsValid() const noexcept {
        return instanceBuffer.IsValid() &&
               indirectCommandBuffer.IsValid() &&
               visibleDrawBuffer.IsValid() &&
               countAndStatsBuffer.IsValid() &&
               meshTaskIndirectBuffer.IsValid() &&
               maxDrawsPerBucket > 0U;
    }
};

struct GpuCullingConfig {
    u32 maxInstances      = 4096U;
    u32 maxDrawsPerBucket = 65536U;
};

class GpuCullingSystem {
public:
    using Config = GpuCullingConfig;

    GpuCullingSystem() = default;
    ~GpuCullingSystem();

    GpuCullingSystem(const GpuCullingSystem&)            = delete;
    GpuCullingSystem& operator=(const GpuCullingSystem&) = delete;
    GpuCullingSystem(GpuCullingSystem&&)                 = delete;
    GpuCullingSystem& operator=(GpuCullingSystem&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    std::span<const u32> cullCompSpirv,
                    const Config& config = {}) noexcept;

    void Shutdown() noexcept;

    // Must be called after device WaitIdle() whenever the unified global geometry pool buffers are recreated.
    bool UpdateGeometryBindings(RhiBufferHandle meshInfoBuffer,
                                RhiBufferHandle meshletBuffer,
                                RhiBufferHandle meshletFirstIndexBuffer) noexcept;

    // Updates Hi-Z pyramid bindings (8 = prevHiZ, 9 = currHiZ) only when physical handles change for frameIndex.
    bool UpdateHiZBindings(u32 frameIndex,
                           RhiTextureHandle prevHiZTexture,
                           RhiTextureHandle currHiZTexture,
                           RhiSamplerHandle nearestSampler) noexcept;

    bool AddToRenderGraph(RenderGraph& graph,
                          u32 frameIndex,
                          const GpuCullParams& params,
                          std::span<const GpuCullInstance> instances,
                          bool clearIndirectCommandsForFallback,
                          GpuCullPassHandles& outHandles,
                          RgTextureHandle prevHiZRg = {}) noexcept;

    bool AddPhase2ToRenderGraph(RenderGraph& graph,
                                u32 frameIndex,
                                const GpuCullParams& phase2Params,
                                u32 instanceCount,
                                RgTextureHandle prevHiZRg,
                                RgTextureHandle currHiZRg,
                                bool clearIndirectCommandsForFallback,
                                GpuCullPassHandles& outPhase2Handles) noexcept;

    // Non-stalling readback from m_statsReadbackBuffers[frameIndex % kRgMaxFramesInFlight].
    bool ReadbackStats(u32 frameIndex, GpuCullStats& outStats) const noexcept;
    bool ReadbackPhase2Stats(u32 frameIndex, GpuCullStats& outStats) const noexcept;

    bool          IsInitialized() const noexcept { return m_initialized; }
    bool          HasGeometryBindings() const noexcept { return m_geometryBound; }
    const Config& GetConfig() const noexcept { return m_config; }

    RhiBufferHandle GetMeshInfoBuffer() const noexcept {
        return m_boundMeshInfoBuffer;
    }
    RhiBufferHandle GetInstanceBuffer(u32 frameIndex) const noexcept {
        return m_instanceBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetVisibleDrawBuffer(u32 frameIndex) const noexcept {
        return m_visibleDrawBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetIndirectCommandBuffer(u32 frameIndex) const noexcept {
        return m_indirectCommandBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetCountAndStatsBuffer(u32 frameIndex) const noexcept {
        return m_countAndStatsBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetMeshTaskIndirectBuffer(u32 frameIndex) const noexcept {
        return m_meshTaskIndirectBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetPhase2VisibleDrawBuffer(u32 frameIndex) const noexcept {
        return m_phase2VisibleDrawBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetPhase2IndirectCommandBuffer(u32 frameIndex) const noexcept {
        return m_phase2IndirectCommandBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetPhase2CountAndStatsBuffer(u32 frameIndex) const noexcept {
        return m_phase2CountAndStatsBuffers[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetPhase2MeshTaskIndirectBuffer(u32 frameIndex) const noexcept {
        return m_phase2MeshTaskIndirectBuffers[frameIndex % kRgMaxFramesInFlight];
    }

private:
    IRhiDevice* m_device        = nullptr;
    Config      m_config{};
    bool        m_initialized   = false;
    bool        m_geometryBound = false;

    RhiShaderHandle              m_cullShader{};
    RhiDescriptorSetLayoutHandle m_cullSetLayout{};
    RhiPipelineHandle            m_cullPipeline{};
    RhiTextureHandle             m_defaultFallbackHiZTex{};
    RhiSamplerHandle             m_defaultNearestSampler{};
    RhiBufferHandle              m_boundMeshInfoBuffer{};

    // Phase 1 per-frame resources
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight> m_cullSets{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_paramsUbo{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_instanceBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_indirectCommandBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_visibleDrawBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_countAndStatsBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_meshTaskIndirectBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_statsReadbackBuffers{};

    // Phase 2 (Two-Phase Hi-Z disocclusion) per-frame resources
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight> m_phase2CullSets{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_phase2ParamsUbo{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_phase2IndirectCommandBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_phase2VisibleDrawBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_phase2CountAndStatsBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_phase2MeshTaskIndirectBuffers{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_phase2StatsReadbackBuffers{};

    // Per-slot Hi-Z descriptor caches to avoid redundant UpdateDescriptorSet calls
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_cachedPrevHiZ{};
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_cachedCurrHiZ{};
    std::array<RhiSamplerHandle, kRgMaxFramesInFlight> m_cachedHiZSampler{};
};

} // namespace ixion
