#pragma once

#include <ixion/core/Capabilities.h>
#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/RenderGraphTypes.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <span>

namespace ixion {

enum class ForwardPlusDebugMode : u32 {
    Pbr            = 0U,
    DebugLambert   = 1U,
    ClusterHeatmap = 2U,
    CsmCascades    = 3U,
    MeshletId      = 4U,
    LodLevel       = 5U
};

struct alignas(16) GpuClusterAabb {
    Vec4 minPoint{0.0f, 0.0f, 0.0f, 0.0f};
    Vec4 maxPoint{0.0f, 0.0f, 0.0f, 0.0f};
};

static_assert(sizeof(GpuClusterAabb) == 32 && alignof(GpuClusterAabb) == 16,
              "Unexpected GpuClusterAabb layout");

struct GpuClusterLightCell {
    u32 offset = 0U;
    u32 count  = 0U;
};

static_assert(sizeof(GpuClusterLightCell) == 8 && alignof(GpuClusterLightCell) == 4,
              "Unexpected GpuClusterLightCell layout");

struct alignas(16) GpuClusterParams {
    Mat4 invProj{1.0f};                 // offset 0
    Mat4 view{1.0f};                    // offset 64
    u32  gridDimX            = 16U;     // offset 128
    u32  gridDimY            = 9U;      // offset 132
    u32  gridDimZ            = 24U;     // offset 136
    u32  totalClusters       = 3456U;   // offset 140
    u32  screenWidth         = 1280U;   // offset 144
    u32  screenHeight        = 720U;    // offset 148
    u32  lightCount          = 0U;      // offset 152
    u32  maxLightsPerCluster = 128U;    // offset 156
    f32  zNear               = 0.1f;    // offset 160
    f32  zFar                = 500.0f;  // offset 164
    f32  sliceScale          = 0.0f;    // offset 168
    f32  sliceBias           = 0.0f;    // offset 172
    u32  debugMode           = 0U;      // offset 176
    u32  maxLightIndices     = 0U;      // offset 180
    u32  pad0                = 0U;      // offset 184
    u32  pad1                = 0U;      // offset 188
};

static_assert(sizeof(GpuClusterParams) == 192 && alignof(GpuClusterParams) == 16,
              "Unexpected GpuClusterParams layout");

struct ClusteredPassHandles {
    RgBufferHandle clusterAabbs{};
    RgBufferHandle lights{};
    RgBufferHandle lightGrid{};
    RgBufferHandle lightIndices{};
    RgBufferHandle atomicCounter{};
};

void ComputeClusterSliceScaleBias(u32 gridDimZ,
                                  f32 zNear,
                                  f32 zFar,
                                  f32& outScale,
                                  f32& outBias) noexcept;

u32 ComputeClusterZSlice(f32 positiveViewDepth,
                         u32 gridDimZ,
                         f32 zNear,
                         f32 sliceScale,
                         f32 sliceBias) noexcept;

class ClusteredLightSystem {
public:
    static constexpr u32 kShaderMaxLightsPerCluster = 128U;

    ClusteredLightSystem() = default;
    ~ClusteredLightSystem();

    ClusteredLightSystem(const ClusteredLightSystem&)            = delete;
    ClusteredLightSystem& operator=(const ClusteredLightSystem&) = delete;
    ClusteredLightSystem(ClusteredLightSystem&&)                 = delete;
    ClusteredLightSystem& operator=(ClusteredLightSystem&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    const TierPolicy& policy,
                    std::span<const u32> buildSpirv,
                    std::span<const u32> cullSpirv) noexcept;

    void Shutdown() noexcept;

    bool AddToRenderGraph(RenderGraph& graph,
                          u32 frameIndex,
                          const Camera& camera,
                          u32 screenWidth,
                          u32 screenHeight,
                          std::span<const GpuLightData> localLights,
                          ForwardPlusDebugMode debugMode,
                          ClusteredPassHandles& outHandles) noexcept;

    bool IsInitialized() const noexcept { return m_initialized; }

    u32 GetGridDimX() const noexcept { return m_gridDimX; }
    u32 GetGridDimY() const noexcept { return m_gridDimY; }
    u32 GetGridDimZ() const noexcept { return m_gridDimZ; }
    u32 GetTotalClusters() const noexcept { return m_totalClusters; }
    u32 GetMaxLightsPerCluster() const noexcept { return m_maxLightsPerCluster; }
    u32 GetMaxLightIndices() const noexcept { return m_maxLightIndices; }

    RhiBufferHandle GetParamsBuffer(u32 frameIndex) const noexcept {
        return m_paramsUbo[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetLightsBuffer(u32 frameIndex) const noexcept {
        return m_lightBuffer[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetLightGridBuffer(u32 frameIndex) const noexcept {
        return m_lightGrid[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetLightIndicesBuffer(u32 frameIndex) const noexcept {
        return m_lightIndexList[frameIndex % kRgMaxFramesInFlight];
    }
    RhiBufferHandle GetAtomicCounterBuffer(u32 frameIndex) const noexcept {
        return m_atomicCounter[frameIndex % kRgMaxFramesInFlight];
    }

    bool WasClusterBuildDispatchedLastFrame() const noexcept {
        return m_wasClusterBuildDispatchedLastFrame;
    }

private:
    IRhiDevice* m_device      = nullptr;
    bool        m_initialized = false;

    u32 m_gridDimX            = 0U;
    u32 m_gridDimY            = 0U;
    u32 m_gridDimZ            = 0U;
    u32 m_totalClusters       = 0U;
    u32 m_maxLightsPerCluster = 0U;
    u32 m_maxLightIndices     = 0U;

    RhiShaderHandle              m_buildShader{};
    RhiShaderHandle              m_cullShader{};
    RhiDescriptorSetLayoutHandle m_computeLayout{};
    RhiPipelineHandle            m_buildPipeline{};
    RhiPipelineHandle            m_cullPipeline{};

    RhiBufferHandle                                          m_clusterAabbBuffer{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_paramsUbo{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_lightBuffer{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_lightGrid{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_lightIndexList{};
    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_atomicCounter{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight> m_computeSets{};

    bool m_frustumBuilt                      = false;
    bool m_wasClusterBuildDispatchedLastFrame = false;
    u32  m_cachedScreenWidth                 = 0U;
    u32  m_cachedScreenHeight                = 0U;
    f32  m_cachedZNear                       = 0.0f;
    f32  m_cachedZFar                        = 0.0f;
    f32  m_cachedProj00                      = 0.0f;
    f32  m_cachedProj11                      = 0.0f;
};

} // namespace ixion
