#pragma once

#include <ixion/core/Capabilities.h>
#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/MeshData.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/RenderGraphTypes.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace ixion {

constexpr u32 kMaxShadowCascades = 4U;

struct alignas(16) GpuShadowData {
    std::array<Mat4, kMaxShadowCascades> lightViewProj{};                       // offset 0..255
    Vec4 cascadeSplits{10.0f, 30.0f, 90.0f, 200.0f};                            // offset 256
    Vec4 shadowParams{0.015f, 1.0f / 2048.0f, 1.0f, 200.0f};                    // offset 272: normalBias, texelSize, strength, maxDist
    u32  cascadeCount  = 0U;                                                    // offset 288
    u32  enabled       = 0U;                                                    // offset 292
    u32  debugCascades = 0U;                                                    // offset 296
    u32  padding       = 0U;                                                    // offset 300
};

static_assert(sizeof(GpuShadowData) == 304 && alignof(GpuShadowData) == 16,
              "Unexpected GpuShadowData layout");

struct alignas(16) ShadowDrawPushConstants {
    Mat4 lightViewProj{1.0f}; // offset 0
    Mat4 model{1.0f};         // offset 64
};

static_assert(sizeof(ShadowDrawPushConstants) == 128 && alignof(ShadowDrawPushConstants) == 16,
              "Unexpected ShadowDrawPushConstants layout");

struct ShadowDrawItem {
    RhiBufferHandle vertexBuffer{};
    RhiBufferHandle indexBuffer{};
    u32             indexCount    = 0U;
    u32             firstIndex    = 0U;
    bool            useU16Indices = false;
    Mat4            model{1.0f};
    bool            doubleSided   = false;
};

struct ShadowSettings {
    f32  maxShadowDistance = 120.0f;
    f32  splitLambda       = 0.65f;
    f32  depthBiasConstant = 1.25f;
    f32  depthBiasSlope    = 1.75f;
    f32  normalBias        = 0.015f;
    f32  shadowStrength    = 1.0f;
    f32  zPadding          = 40.0f;
    bool enabled           = true;
    bool debugCascades     = false;
};

void ComputeCascadedShadowSplits(f32 zNear,
                                 f32 zFar,
                                 f32 maxShadowDistance,
                                 u32 cascadeCount,
                                 f32 lambda,
                                 std::array<f32, kMaxShadowCascades>& outSplits) noexcept;

GpuShadowData BuildCascadedShadowData(const Camera& camera,
                                      const Vec3& sunDirection,
                                      u32 resolution,
                                      u32 cascadeCount,
                                      const ShadowSettings& settings = {}) noexcept;

class ShadowMapPass {
public:
    ShadowMapPass() = default;
    ~ShadowMapPass();

    ShadowMapPass(const ShadowMapPass&)            = delete;
    ShadowMapPass& operator=(const ShadowMapPass&) = delete;
    ShadowMapPass(ShadowMapPass&&)                 = delete;
    ShadowMapPass& operator=(ShadowMapPass&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    const TierPolicy& policy,
                    std::span<const u32> shadowVertSpirv) noexcept;

    bool Initialize(IRhiDevice& device,
                    u32 resolution,
                    u32 cascadeCount,
                    std::span<const u32> shadowVertSpirv) noexcept;

    void Shutdown() noexcept;

    bool AddToRenderGraph(RenderGraph& graph,
                          u32 frameIndex,
                          const Camera& camera,
                          const Vec3& sunDirection,
                          const ShadowSettings& settings,
                          std::span<const ShadowDrawItem> drawItems,
                          RgTextureHandle& outShadowMapHandle) noexcept;

    bool                         IsInitialized() const noexcept { return m_initialized; }
    bool                         IsActive() const noexcept { return m_initialized && m_active; }
    u32                          GetCascadeCount() const noexcept { return m_cascadeCount; }
    u32                          GetResolution() const noexcept { return m_resolution; }
    RhiDescriptorSetLayoutHandle GetSetLayout() const noexcept { return m_shadowSetLayout; }
    RhiDescriptorSetHandle       GetDescriptorSet(u32 frameIndex) const noexcept {
        return m_shadowSets[frameIndex % kRgMaxFramesInFlight];
    }
    RhiTextureHandle             GetShadowMapTexture() const noexcept { return m_shadowMapArray; }
    const GpuShadowData&         GetLastShadowData() const noexcept {
        static const GpuShadowData kEmpty{};
        return m_lastShadowData ? *m_lastShadowData : kEmpty;
    }

private:
    IRhiDevice* m_device       = nullptr;
    bool        m_initialized  = false;
    bool        m_active       = false;
    u32         m_resolution   = 0U;
    u32         m_cascadeCount = 0U;

    RhiShaderHandle              m_shadowVertShader{};
    RhiDescriptorSetLayoutHandle m_shadowSetLayout{};
    RhiPipelineHandle            m_pipelineBackCull{};
    RhiPipelineHandle            m_pipelineDoubleSided{};
    RhiTextureHandle             m_shadowMapArray{};
    RhiSamplerHandle             m_shadowCompareSampler{};

    std::array<RhiBufferHandle, kRgMaxFramesInFlight>             m_shadowUbo{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight>      m_shadowSets{};
    std::array<std::vector<ShadowDrawItem>, kRgMaxFramesInFlight> m_frameDrawItems{};
    std::unique_ptr<GpuShadowData>                                m_lastShadowData{};
};

} // namespace ixion
