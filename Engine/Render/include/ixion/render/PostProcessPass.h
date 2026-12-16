#pragma once

#include <ixion/core/Types.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/RenderGraphTypes.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <span>

namespace ixion {

constexpr u32 kMaxBloomMipCount = 6U;

enum class TonemapOperator : u32 {
    AcesFilmic = 0U,
    Reinhard   = 1U,
    NoneLinear = 2U
};

struct alignas(16) GpuPostProcessParams {
    f32 exposure          = 1.0f;                                        // offset 0
    f32 bloomIntensity    = 0.08f;                                       // offset 4
    u32 bloomEnabled      = 1U;                                          // offset 8
    u32 tonemapOperator   = static_cast<u32>(TonemapOperator::AcesFilmic); // offset 12
    f32 bloomThreshold    = 1.0f;                                        // offset 16
    f32 bloomSoftKnee     = 0.5f;                                        // offset 20
    f32 bloomFilterRadius = 1.0f;                                        // offset 24
    u32 padding           = 0U;                                          // offset 28
};

static_assert(sizeof(GpuPostProcessParams) == 32 && alignof(GpuPostProcessParams) == 16,
              "Unexpected GpuPostProcessParams layout");

struct PostProcessSettings {
    f32             exposure          = 1.0f;
    f32             bloomThreshold    = 1.0f;
    f32             bloomSoftKnee     = 0.5f;
    f32             bloomIntensity    = 0.08f;
    f32             bloomFilterRadius = 1.0f;
    bool            bloomEnabled      = true;
    TonemapOperator tonemapOperator   = TonemapOperator::AcesFilmic;

    void Sanitize() noexcept;
};

struct PostProcessShaderBytecode {
    std::span<const u32> bloomDownsampleSpirv{};
    std::span<const u32> bloomUpsampleSpirv{};
    std::span<const u32> tonemapVertSpirv{};
    std::span<const u32> tonemapFragSpirv{};
};

class PostProcessPass {
public:
    PostProcessPass() = default;
    ~PostProcessPass();

    PostProcessPass(const PostProcessPass&)            = delete;
    PostProcessPass& operator=(const PostProcessPass&) = delete;
    PostProcessPass(PostProcessPass&&)                 = delete;
    PostProcessPass& operator=(PostProcessPass&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    RhiFormat outputFormat,
                    const PostProcessShaderBytecode& shaders,
                    u32 width,
                    u32 height,
                    u32 bloomMipCount = 5U) noexcept;

    bool Resize(u32 newWidth, u32 newHeight) noexcept;
    void Shutdown() noexcept;

    bool PrepareFrameDescriptors(u32 frameIndex,
                                 RhiTextureHandle hdrColorPhys,
                                 bool bloomEnabled) noexcept;

    bool AddToRenderGraph(RenderGraph& graph,
                          u32 frameIndex,
                          RgTextureHandle hdrColorHandle,
                          RgTextureHandle outputTargetHandle,
                          const PostProcessSettings& settings) noexcept;

    bool IsInitialized() const noexcept { return m_initialized; }
    u32  GetWidth() const noexcept { return m_width; }
    u32  GetHeight() const noexcept { return m_height; }
    u32  GetActiveBloomMipCount() const noexcept { return m_activeMipCount; }

private:
    void DestroyBloomChain() noexcept;
    bool RebuildBloomChain(u32 width, u32 height) noexcept;

    IRhiDevice* m_device            = nullptr;
    bool        m_initialized       = false;
    RhiFormat   m_outputFormat      = RhiFormat::BGRA8_SRGB;
    u32         m_width             = 0U;
    u32         m_height            = 0U;
    u32         m_requestedMipCount = 0U;
    u32         m_activeMipCount    = 0U;

    RhiShaderHandle m_bloomDownShader{};
    RhiShaderHandle m_bloomUpShader{};
    RhiShaderHandle m_tonemapVertShader{};
    RhiShaderHandle m_tonemapFragShader{};

    RhiDescriptorSetLayoutHandle m_bloomDownLayout{};
    RhiDescriptorSetLayoutHandle m_bloomUpLayout{};
    RhiDescriptorSetLayoutHandle m_tonemapLayout{};

    RhiPipelineHandle m_bloomDownPipeline{};
    RhiPipelineHandle m_bloomUpPipeline{};
    RhiPipelineHandle m_tonemapPipeline{};

    RhiSamplerHandle m_linearClampSampler{};
    RhiTextureHandle m_blackFallbackTex{};

    std::array<RhiTextureHandle, kMaxBloomMipCount> m_bloomDown{};
    std::array<RhiTextureHandle, kMaxBloomMipCount> m_bloomUp{};
    std::array<u32, kMaxBloomMipCount>              m_mipWidths{};
    std::array<u32, kMaxBloomMipCount>              m_mipHeights{};

    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight> m_downsampleFirstSets{};
    std::array<RhiDescriptorSetHandle, kMaxBloomMipCount>    m_downsampleChainSets{};
    std::array<RhiDescriptorSetHandle, kMaxBloomMipCount>    m_upsampleSets{};

    std::array<RhiBufferHandle, kRgMaxFramesInFlight>        m_paramsUbo{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight> m_tonemapSets{};

    // Handle caches to avoid redundant UpdateDescriptorSet calls in steady state
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_cachedDownsampleHdr{};
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_cachedTonemapHdr{};
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_cachedTonemapBloom{};
};

} // namespace ixion
