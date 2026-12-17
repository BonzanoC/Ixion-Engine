#pragma once

#include "ixion/core/Types.h"
#include "ixion/rhi/IRhiCommandList.h"
#include "ixion/rhi/IRhiDevice.h"
#include "ixion/rhi/RhiTypes.h"

#include <span>
#include <vector>

struct ImDrawData;
struct ImTextureData;

namespace ixion {

struct ImGuiRhiConfig {
    RhiFormat colorFormat           = RhiFormat::BGRA8_SRGB;
    u32       maxFramesInFlight     = 2U;
    u32       maxRegisteredTextures = 64U;
};

class ImGuiRhiRenderer {
public:
    ImGuiRhiRenderer() noexcept = default;
    ~ImGuiRhiRenderer();

    ImGuiRhiRenderer(const ImGuiRhiRenderer&) = delete;
    ImGuiRhiRenderer& operator=(const ImGuiRhiRenderer&) = delete;

    // Must be called after ImGui::CreateContext() so BackendFlags can be configured.
    bool Initialize(IRhiDevice& device,
                    const ImGuiRhiConfig& config,
                    std::span<const u32> vertSpirv,
                    std::span<const u32> fragSpirv) noexcept;

    void Shutdown() noexcept;

    bool IsInitialized() const noexcept { return m_initialized; }

    // Registers an external RhiTextureHandle (e.g. offscreen viewport) and returns a non-zero ImTextureID.
    // Returns 0 on failure.
    u64  RegisterTexture(RhiTextureHandle texture, bool linearFilter = true) noexcept;

    // Unregisters a previously registered external texture. Never destroys ImGui-managed font textures.
    void UnregisterTexture(u64 textureId) noexcept;

    // Must be called outside any active RenderPass before RenderDrawData().
    // Handles ImGui 1.92+/1.93+ dynamic ImTextureData requests and dynamic VB/IB uploads.
    bool PrepareFrame(u32 frameIndex, const ImDrawData* drawData) noexcept;

    // Must be called inside an active RenderPass (direct or RenderGraph pass).
    void RenderDrawData(IRhiCommandList& cmd, u32 frameIndex, const ImDrawData* drawData) noexcept;

    usize GetVertexBufferCapacityBytes(u32 frameIndex) const noexcept;
    usize GetIndexBufferCapacityBytes(u32 frameIndex) const noexcept;

private:
    struct FrameBufferSlot {
        RhiBufferHandle vertexBuffer{};
        usize           vertexCapacityBytes = 0U;
        RhiBufferHandle indexBuffer{};
        usize           indexCapacityBytes  = 0U;
    };

    struct TextureSlot {
        RhiDescriptorSetHandle descriptorSet{};
        RhiTextureHandle       ownedTexture{};
        u32                    generation = 1U;
        bool                   occupied   = false;
        bool                   isManaged  = false;
    };

    static u64  EncodeTextureId(u32 slotIndex, u32 generation) noexcept;
    static bool DecodeTextureId(u64 textureId, u32& outSlotIndex, u32& outGeneration) noexcept;

    u64                    AllocateTextureSlot(RhiTextureHandle texture,
                                               bool linearFilter,
                                               bool isManaged) noexcept;
    RhiDescriptorSetHandle ResolveDescriptorSet(u64 textureId) const noexcept;
    void                   ReleaseTextureSlot(u32 slotIndex) noexcept;
    bool                   ProcessImGuiTexture(ImTextureData* tex) noexcept;

    IRhiDevice*                  m_device              = nullptr;
    ImGuiRhiConfig               m_config{};
    bool                         m_initialized         = false;

    RhiDescriptorSetLayoutHandle m_textureSetLayout{};
    RhiSamplerHandle             m_linearSampler{};
    RhiSamplerHandle             m_nearestSampler{};
    RhiShaderHandle              m_vertShader{};
    RhiShaderHandle              m_fragShader{};
    RhiPipelineHandle            m_pipeline{};

    std::vector<FrameBufferSlot> m_frameBuffers{};
    std::vector<TextureSlot>     m_textureSlots{};
    std::vector<u8>              m_stagingVertexBytes{};
    std::vector<u8>              m_stagingIndexBytes{};
};

} // namespace ixion
