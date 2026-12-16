#pragma once

#include <ixion/render/RenderGraphTypes.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <vector>

namespace ixion {

class TransientResourcePool {
public:
    explicit TransientResourcePool(IRhiDevice& device, u32 evictionFrameThreshold = 4U) noexcept;
    ~TransientResourcePool();

    TransientResourcePool(const TransientResourcePool&)            = delete;
    TransientResourcePool& operator=(const TransientResourcePool&) = delete;
    TransientResourcePool(TransientResourcePool&&)                 = delete;
    TransientResourcePool& operator=(TransientResourcePool&&)      = delete;

    void BeginFrame() noexcept;

    RhiTextureHandle AcquireTexture(const RhiTextureDesc& desc,
                                    u32 firstPass,
                                    u32 lastPass,
                                    bool* outAliased = nullptr) noexcept;

    RhiBufferHandle AcquireBuffer(const RhiBufferDesc& desc,
                                  u32 firstPass,
                                  u32 lastPass,
                                  bool* outAliased = nullptr) noexcept;

    void PurgeUnused() noexcept;
    void Shutdown() noexcept;

    u32 GetLiveTextureCount() const noexcept;
    u32 GetLiveBufferCount() const noexcept;

private:
    struct PassInterval {
        u32 firstPass = 0U;
        u32 lastPass  = 0U;
    };

    struct TextureKey {
        u32             width       = 0U;
        u32             height      = 0U;
        u32             mipLevels   = 1U;
        u32             arrayLayers = 1U;
        RhiTextureType  type        = RhiTextureType::Texture2D;
        RhiFormat       format      = RhiFormat::Unknown;
        RhiTextureUsage usage       = RhiTextureUsage::None;

        constexpr bool operator==(const TextureKey&) const noexcept = default;
    };

    struct BufferKey {
        usize          sizeBytes   = 0U;
        RhiBufferUsage usage       = RhiBufferUsage::None;
        RhiMemoryUsage memoryUsage = RhiMemoryUsage::GpuOnly;

        constexpr bool operator==(const BufferKey&) const noexcept = default;
    };

    struct TextureEntry {
        TextureKey                                 key{};
        RhiTextureHandle                           handle{};
        std::array<PassInterval, kRgMaxPasses>     intervals{};
        u32                                        intervalCount = 0U;
        u32                                        framesIdle    = 0U;
        bool                                       usedThisFrame = false;
    };

    struct BufferEntry {
        BufferKey                                  key{};
        RhiBufferHandle                            handle{};
        std::array<PassInterval, kRgMaxPasses>     intervals{};
        u32                                        intervalCount = 0U;
        u32                                        framesIdle    = 0U;
        bool                                       usedThisFrame = false;
    };

    static bool IntervalsOverlap(const std::array<PassInterval, kRgMaxPasses>& intervals,
                                 u32 count,
                                 u32 firstPass,
                                 u32 lastPass) noexcept;

    IRhiDevice&               m_device;
    u32                       m_evictionFrameThreshold = 4U;
    u64                       m_frameCounter           = 0U;
    std::vector<TextureEntry> m_textures;
    std::vector<BufferEntry>  m_buffers;
};

} // namespace ixion
