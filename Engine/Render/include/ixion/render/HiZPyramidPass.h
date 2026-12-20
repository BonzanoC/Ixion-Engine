#pragma once

#include <ixion/core/Types.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <span>

namespace ixion {

inline constexpr u32 kMaxHiZMipLevels = 14U; // Covers up to 8192x8192

u32 ComputeHiZMipCount(u32 width, u32 height) noexcept;

class HiZPyramidPass {
public:
    HiZPyramidPass() = default;
    ~HiZPyramidPass();

    HiZPyramidPass(const HiZPyramidPass&)            = delete;
    HiZPyramidPass& operator=(const HiZPyramidPass&) = delete;
    HiZPyramidPass(HiZPyramidPass&&)                 = delete;
    HiZPyramidPass& operator=(HiZPyramidPass&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    std::span<const u32> hiZDownsampleCompSpirv,
                    u32 width,
                    u32 height) noexcept;

    void Shutdown() noexcept;

    bool Resize(u32 newWidth, u32 newHeight) noexcept;
    void InvalidateHistory() noexcept;

    bool AddBuildToRenderGraph(RenderGraph& graph,
                               u32 frameIndex,
                               RgTextureHandle depthTarget,
                               RgTextureHandle& outHiZHandle) noexcept;

    bool             IsInitialized() const noexcept { return m_initialized; }
    bool             IsPyramidValid(u32 slot) const noexcept { return m_hiZValid[slot % kRgMaxFramesInFlight]; }
    RhiTextureHandle GetPyramidTexture(u32 slot) const noexcept { return m_hiZTextures[slot % kRgMaxFramesInFlight]; }
    RhiTextureHandle GetFallbackTexture() const noexcept { return m_fallbackFarDepthTex; }
    RhiSamplerHandle GetSampler() const noexcept { return m_nearestClampSampler; }
    u32              GetWidth() const noexcept { return m_width; }
    u32              GetHeight() const noexcept { return m_height; }
    u32              GetMipCount() const noexcept { return m_mipCount; }

private:
    bool RebuildPyramids(u32 width, u32 height) noexcept;
    void DestroyPyramids() noexcept;
    void ExecuteBuildPass(const RgPassContext& ctx,
                          u32 slot,
                          RgTextureHandle depthTarget,
                          RgTextureHandle hiZTarget) noexcept;

    IRhiDevice* m_device      = nullptr;
    bool        m_initialized = false;
    u32         m_width       = 0U;
    u32         m_height      = 0U;
    u32         m_mipCount    = 0U;

    RhiShaderHandle              m_downsampleShader{};
    RhiDescriptorSetLayoutHandle m_downsampleSetLayout{};
    RhiPipelineHandle            m_downsamplePipeline{};
    RhiSamplerHandle             m_nearestClampSampler{};
    RhiTextureHandle             m_fallbackFarDepthTex{};

    std::array<RhiTextureHandle, kRgMaxFramesInFlight>                                     m_hiZTextures{};
    std::array<bool, kRgMaxFramesInFlight>                                                 m_hiZValid{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight>                               m_mip0Sets{};
    std::array<RhiTextureHandle, kRgMaxFramesInFlight>                                     m_cachedMip0Depth{};
    std::array<std::array<RhiDescriptorSetHandle, kMaxHiZMipLevels>, kRgMaxFramesInFlight> m_downsampleSets{};
};

} // namespace ixion
