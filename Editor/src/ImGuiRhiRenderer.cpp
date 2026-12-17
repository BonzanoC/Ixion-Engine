#include "ixion/editor/ImGuiRhiRenderer.h"
#include "ixion/core/Log.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>

namespace ixion {
namespace {

static_assert(sizeof(ImDrawVert) == 20U, "Unexpected ImDrawVert size");
static_assert(offsetof(ImDrawVert, pos) == 0U, "Unexpected ImDrawVert::pos offset");
static_assert(offsetof(ImDrawVert, uv) == 8U, "Unexpected ImDrawVert::uv offset");
static_assert(offsetof(ImDrawVert, col) == 16U, "Unexpected ImDrawVert::col offset");
static_assert(sizeof(ImDrawIdx) == 2U || sizeof(ImDrawIdx) == 4U, "Unsupported ImDrawIdx size");

struct ImGuiPushConstants {
    f32 scaleX     = 1.0f;
    f32 scaleY     = 1.0f;
    f32 translateX = 0.0f;
    f32 translateY = 0.0f;
};
static_assert(sizeof(ImGuiPushConstants) == 16U, "Unexpected ImGuiPushConstants size");

constexpr u32   kManagedTextureReserveSlots = 8U;
constexpr usize kInitialVertexCapacityBytes = 4096U * sizeof(ImDrawVert);
constexpr usize kInitialIndexCapacityBytes  = 8192U * sizeof(ImDrawIdx);

} // namespace

ImGuiRhiRenderer::~ImGuiRhiRenderer() {
    Shutdown();
}

u64 ImGuiRhiRenderer::EncodeTextureId(u32 slotIndex, u32 generation) noexcept {
    return (static_cast<u64>(generation) << 32U) | static_cast<u64>(slotIndex + 1U);
}

bool ImGuiRhiRenderer::DecodeTextureId(u64 textureId, u32& outSlotIndex, u32& outGeneration) noexcept {
    if (textureId == 0ULL) {
        return false;
    }
    const u32 encodedSlot = static_cast<u32>(textureId & 0xFFFFFFFFULL);
    const u32 generation  = static_cast<u32>((textureId >> 32U) & 0xFFFFFFFFULL);
    if (encodedSlot == 0U || generation == 0U) {
        return false;
    }
    outSlotIndex  = encodedSlot - 1U;
    outGeneration = generation;
    return true;
}

bool ImGuiRhiRenderer::Initialize(IRhiDevice& device,
                                  const ImGuiRhiConfig& config,
                                  std::span<const u32> vertSpirv,
                                  std::span<const u32> fragSpirv) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    if (config.maxFramesInFlight == 0U || config.maxRegisteredTextures == 0U ||
        config.colorFormat == RhiFormat::Unknown || vertSpirv.empty() || fragSpirv.empty()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer::Initialize rejected invalid config or empty SPIR-V.");
        return false;
    }

    m_device = &device;
    m_config = config;

    // 1. Descriptor set layout: Set 0, binding 0 -> CombinedImageSampler (Fragment)
    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 1U;
    layoutDesc.bindings[0]  = RhiDescriptorBinding{
        0U,
        RhiDescriptorType::CombinedImageSampler,
        1U,
        RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::None
    };
    layoutDesc.debugName = "ImGuiTextureSetLayout";
    m_textureSetLayout = m_device->CreateDescriptorSetLayout(layoutDesc);
    if (!m_textureSetLayout.IsValid()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to create descriptor set layout.");
        Shutdown();
        return false;
    }

    // 2. Linear and nearest samplers (ClampToEdge, anisotropy 1.0f)
    RhiSamplerDesc linearDesc{};
    linearDesc.minFilter     = RhiFilterMode::Linear;
    linearDesc.magFilter     = RhiFilterMode::Linear;
    linearDesc.addressU      = RhiAddressMode::ClampToEdge;
    linearDesc.addressV      = RhiAddressMode::ClampToEdge;
    linearDesc.addressW      = RhiAddressMode::ClampToEdge;
    linearDesc.maxAnisotropy = 1.0f;
    linearDesc.debugName     = "ImGuiLinearSampler";
    m_linearSampler = m_device->CreateSampler(linearDesc);
    if (!m_linearSampler.IsValid()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to create linear sampler.");
        Shutdown();
        return false;
    }

    RhiSamplerDesc nearestDesc{};
    nearestDesc.minFilter     = RhiFilterMode::Nearest;
    nearestDesc.magFilter     = RhiFilterMode::Nearest;
    nearestDesc.addressU      = RhiAddressMode::ClampToEdge;
    nearestDesc.addressV      = RhiAddressMode::ClampToEdge;
    nearestDesc.addressW      = RhiAddressMode::ClampToEdge;
    nearestDesc.maxAnisotropy = 1.0f;
    nearestDesc.debugName     = "ImGuiNearestSampler";
    m_nearestSampler = m_device->CreateSampler(nearestDesc);
    if (!m_nearestSampler.IsValid()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to create nearest sampler.");
        Shutdown();
        return false;
    }

    // 3. Shaders
    m_vertShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, vertSpirv, "main", "ImGuiVS"
    });
    m_fragShader = m_device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Fragment, fragSpirv, "main", "ImGuiFS"
    });
    if (!m_vertShader.IsValid() || !m_fragShader.IsValid()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to create ImGui shaders.");
        Shutdown();
        return false;
    }

    // 4. Graphics pipeline (Alpha blending, Fill, no culling, no depth test/write)
    const std::array<RhiVertexBinding, 1> vertexBindings{{
        RhiVertexBinding{0U, static_cast<u32>(sizeof(ImDrawVert)), false}
    }};
    const std::array<RhiVertexAttribute, 3> vertexAttributes{{
        RhiVertexAttribute{0U, 0U, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(ImDrawVert, pos))},
        RhiVertexAttribute{1U, 0U, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(ImDrawVert, uv))},
        RhiVertexAttribute{2U, 0U, RhiFormat::RGBA8_UNORM,  static_cast<u32>(offsetof(ImDrawVert, col))}
    }};
    const std::array<RhiDescriptorSetLayoutHandle, 1> setLayouts{{m_textureSetLayout}};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        RhiPushConstantRange{RhiShaderStageFlags::Vertex, 0U, static_cast<u32>(sizeof(ImGuiPushConstants))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader         = m_vertShader;
    pipeDesc.fragmentShader       = m_fragShader;
    pipeDesc.vertexBindings       = vertexBindings;
    pipeDesc.vertexAttributes     = vertexAttributes;
    pipeDesc.descriptorSetLayouts = setLayouts;
    pipeDesc.pushConstantRanges   = pushRanges;
    pipeDesc.topology             = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode             = RhiCullMode::None;
    pipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat          = config.colorFormat;
    pipeDesc.depthFormat          = RhiFormat::Unknown;
    pipeDesc.depthTestEnable      = false;
    pipeDesc.depthWriteEnable     = false;
    pipeDesc.blendMode            = RhiBlendMode::Alpha;
    pipeDesc.polygonMode          = RhiPolygonMode::Fill;
    pipeDesc.debugName            = "ImGuiOverlayPipeline";

    m_pipeline = m_device->CreateGraphicsPipeline(pipeDesc);
    if (!m_pipeline.IsValid()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to create graphics pipeline.");
        Shutdown();
        return false;
    }

    // 5. Frame buffer slots and texture registry slots
    m_frameBuffers.assign(config.maxFramesInFlight, FrameBufferSlot{});
    m_textureSlots.assign(static_cast<usize>(config.maxRegisteredTextures) + kManagedTextureReserveSlots, TextureSlot{});

    // 6. Configure active Dear ImGui context backend flags (1.93.2 WIP with IMGUI_HAS_TEXTURES)
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGuiIO& io            = ImGui::GetIO();
        io.BackendRendererName = "ixion_rhi";
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
#if defined(IMGUI_HAS_TEXTURES)
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
#else
        unsigned char* pixels = nullptr;
        int            texW   = 0;
        int            texH   = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &texW, &texH);
        if (pixels != nullptr && texW > 0 && texH > 0) {
            RhiTextureDesc fontDesc{};
            fontDesc.width     = static_cast<u32>(texW);
            fontDesc.height    = static_cast<u32>(texH);
            fontDesc.mipLevels = 1U;
            fontDesc.format    = RhiFormat::RGBA8_UNORM;
            fontDesc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
            fontDesc.debugName = "ImGuiFontAtlas";
            const RhiTextureHandle fontTex = m_device->CreateTexture(fontDesc);
            const usize byteSize = static_cast<usize>(texW) * static_cast<usize>(texH) * 4U;
            if (!fontTex.IsValid() ||
                !m_device->UploadTextureData(fontTex, pixels, byteSize, fontDesc.width, fontDesc.height, RhiFormat::RGBA8_UNORM)) {
                if (fontTex.IsValid()) {
                    m_device->DestroyTexture(fontTex);
                }
                Shutdown();
                return false;
            }
            const u64 fontId = AllocateTextureSlot(fontTex, true, true);
            if (fontId == 0ULL) {
                m_device->DestroyTexture(fontTex);
                Shutdown();
                return false;
            }
            io.Fonts->SetTexID(static_cast<ImTextureID>(fontId));
        }
#endif
    }

    m_initialized = true;
    return true;
}

void ImGuiRhiRenderer::Shutdown() noexcept {
    if (m_device == nullptr) {
        m_initialized = false;
        return;
    }

    m_device->WaitIdle();

    if (ImGui::GetCurrentContext() != nullptr) {
#if defined(IMGUI_HAS_TEXTURES)
        ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
        for (ImTextureData* tex : platformIo.Textures) {
            if (tex != nullptr && tex->RefCount == 1) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
#endif
        ImGuiIO& io            = ImGui::GetIO();
        io.BackendRendererName = nullptr;
        io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
    }

    for (FrameBufferSlot& fb : m_frameBuffers) {
        if (fb.vertexBuffer.IsValid()) {
            m_device->DestroyBuffer(fb.vertexBuffer);
            fb.vertexBuffer = {};
        }
        if (fb.indexBuffer.IsValid()) {
            m_device->DestroyBuffer(fb.indexBuffer);
            fb.indexBuffer = {};
        }
        fb.vertexCapacityBytes = 0U;
        fb.indexCapacityBytes  = 0U;
    }
    m_frameBuffers.clear();

    for (u32 i = 0; i < static_cast<u32>(m_textureSlots.size()); ++i) {
        if (m_textureSlots[i].occupied) {
            ReleaseTextureSlot(i);
        }
    }
    m_textureSlots.clear();

    if (m_pipeline.IsValid()) {
        m_device->DestroyPipeline(m_pipeline);
        m_pipeline = {};
    }
    if (m_fragShader.IsValid()) {
        m_device->DestroyShader(m_fragShader);
        m_fragShader = {};
    }
    if (m_vertShader.IsValid()) {
        m_device->DestroyShader(m_vertShader);
        m_vertShader = {};
    }
    if (m_nearestSampler.IsValid()) {
        m_device->DestroySampler(m_nearestSampler);
        m_nearestSampler = {};
    }
    if (m_linearSampler.IsValid()) {
        m_device->DestroySampler(m_linearSampler);
        m_linearSampler = {};
    }
    if (m_textureSetLayout.IsValid()) {
        m_device->DestroyDescriptorSetLayout(m_textureSetLayout);
        m_textureSetLayout = {};
    }

    m_stagingVertexBytes.clear();
    m_stagingIndexBytes.clear();
    m_device      = nullptr;
    m_initialized = false;
}

u64 ImGuiRhiRenderer::AllocateTextureSlot(RhiTextureHandle texture,
                                          bool linearFilter,
                                          bool isManaged) noexcept {
    if (m_device == nullptr || !texture.IsValid() || !m_textureSetLayout.IsValid()) {
        return 0ULL;
    }

    u32 freeIndex = static_cast<u32>(m_textureSlots.size());
    for (u32 i = 0; i < static_cast<u32>(m_textureSlots.size()); ++i) {
        if (!m_textureSlots[i].occupied) {
            freeIndex = i;
            break;
        }
    }
    if (freeIndex >= static_cast<u32>(m_textureSlots.size())) {
        IX_LOG_WARN("EditorUI", "ImGuiRhiRenderer texture registry full (%zu slots).", m_textureSlots.size());
        return 0ULL;
    }

    const RhiDescriptorSetHandle descSet = m_device->CreateDescriptorSet(m_textureSetLayout);
    if (!descSet.IsValid()) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to allocate texture descriptor set.");
        return 0ULL;
    }

    RhiDescriptorWrite write{};
    write.set          = descSet;
    write.binding      = 0U;
    write.arrayElement = 0U;
    write.type         = RhiDescriptorType::CombinedImageSampler;
    write.texture      = texture;
    write.sampler      = linearFilter ? m_linearSampler : m_nearestSampler;
    if (!m_device->UpdateDescriptorSet(write)) {
        m_device->DestroyDescriptorSet(descSet);
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to update texture descriptor set.");
        return 0ULL;
    }

    TextureSlot& slot  = m_textureSlots[freeIndex];
    slot.descriptorSet = descSet;
    slot.ownedTexture  = isManaged ? texture : RhiTextureHandle{};
    slot.occupied      = true;
    slot.isManaged     = isManaged;
    if (slot.generation == 0U) {
        slot.generation = 1U;
    }

    return EncodeTextureId(freeIndex, slot.generation);
}

void ImGuiRhiRenderer::ReleaseTextureSlot(u32 slotIndex) noexcept {
    if (m_device == nullptr || slotIndex >= static_cast<u32>(m_textureSlots.size())) {
        return;
    }
    TextureSlot& slot = m_textureSlots[slotIndex];
    if (!slot.occupied) {
        return;
    }

    if (slot.descriptorSet.IsValid()) {
        m_device->DestroyDescriptorSet(slot.descriptorSet);
        slot.descriptorSet = {};
    }
    if (slot.isManaged && slot.ownedTexture.IsValid()) {
        m_device->DestroyTexture(slot.ownedTexture);
        slot.ownedTexture = {};
    }

    slot.occupied  = false;
    slot.isManaged = false;
    ++slot.generation;
    if (slot.generation == 0U) {
        slot.generation = 1U;
    }
}

RhiDescriptorSetHandle ImGuiRhiRenderer::ResolveDescriptorSet(u64 textureId) const noexcept {
    u32 slotIndex  = 0U;
    u32 generation = 0U;
    if (!DecodeTextureId(textureId, slotIndex, generation)) {
        return {};
    }
    if (slotIndex >= static_cast<u32>(m_textureSlots.size())) {
        return {};
    }
    const TextureSlot& slot = m_textureSlots[slotIndex];
    if (!slot.occupied || slot.generation != generation) {
        return {};
    }
    return slot.descriptorSet;
}

u64 ImGuiRhiRenderer::RegisterTexture(RhiTextureHandle texture, bool linearFilter) noexcept {
    if (!m_initialized || m_device == nullptr || !texture.IsValid()) {
        return 0ULL;
    }
    return AllocateTextureSlot(texture, linearFilter, false);
}

void ImGuiRhiRenderer::UnregisterTexture(u64 textureId) noexcept {
    if (!m_initialized || m_device == nullptr) {
        return;
    }

    u32 slotIndex  = 0U;
    u32 generation = 0U;
    if (!DecodeTextureId(textureId, slotIndex, generation)) {
        return;
    }
    if (slotIndex >= static_cast<u32>(m_textureSlots.size())) {
        return;
    }

    const TextureSlot& slot = m_textureSlots[slotIndex];
    if (!slot.occupied || slot.generation != generation || slot.isManaged) {
        return;
    }

    ReleaseTextureSlot(slotIndex);
}

bool ImGuiRhiRenderer::ProcessImGuiTexture(ImTextureData* tex) noexcept {
#if defined(IMGUI_HAS_TEXTURES)
    if (tex == nullptr || tex->Status == ImTextureStatus_OK) {
        return true;
    }

    if (tex->Status == ImTextureStatus_WantCreate) {
        if (tex->Format != ImTextureFormat_RGBA32 || tex->Width <= 0 || tex->Height <= 0 || tex->Pixels == nullptr) {
            IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer unsupported ImTextureData format/dimensions on WantCreate.");
            return false;
        }

        RhiTextureDesc texDesc{};
        texDesc.width     = static_cast<u32>(tex->Width);
        texDesc.height    = static_cast<u32>(tex->Height);
        texDesc.mipLevels = 1U;
        texDesc.format    = RhiFormat::RGBA8_UNORM;
        texDesc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
        texDesc.debugName = "ImGuiFontAtlas";

        const RhiTextureHandle rhiTex = m_device->CreateTexture(texDesc);
        if (!rhiTex.IsValid()) {
            IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to create ImGui managed texture (%dx%d).",
                         tex->Width, tex->Height);
            return false;
        }

        const usize uploadBytes = static_cast<usize>(tex->GetSizeInBytes());
        if (!m_device->UploadTextureData(rhiTex, tex->Pixels, uploadBytes, texDesc.width, texDesc.height, RhiFormat::RGBA8_UNORM)) {
            m_device->DestroyTexture(rhiTex);
            IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to upload ImGui managed texture pixels.");
            return false;
        }

        const u64 texId = AllocateTextureSlot(rhiTex, true, true);
        if (texId == 0ULL) {
            m_device->DestroyTexture(rhiTex);
            return false;
        }

        tex->SetTexID(static_cast<ImTextureID>(texId));
        tex->SetStatus(ImTextureStatus_OK);
        return true;
    }

    if (tex->Status == ImTextureStatus_WantUpdates) {
        u32 slotIndex  = 0U;
        u32 generation = 0U;
        const u64 texId = static_cast<u64>(tex->GetTexID());
        if (!DecodeTextureId(texId, slotIndex, generation) || slotIndex >= static_cast<u32>(m_textureSlots.size())) {
            return false;
        }
        const TextureSlot& slot = m_textureSlots[slotIndex];
        if (!slot.occupied || !slot.isManaged || slot.generation != generation || !slot.ownedTexture.IsValid() ||
            tex->Pixels == nullptr || tex->Width <= 0 || tex->Height <= 0) {
            return false;
        }

        // Synchronize before updating a texture that may be sampled by an in-flight frame.
        m_device->WaitIdle();
        const usize uploadBytes = static_cast<usize>(tex->GetSizeInBytes());
        if (!m_device->UploadTextureData(slot.ownedTexture,
                                         tex->Pixels,
                                         uploadBytes,
                                         static_cast<u32>(tex->Width),
                                         static_cast<u32>(tex->Height),
                                         RhiFormat::RGBA8_UNORM)) {
            IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to update ImGui managed texture.");
            return false;
        }

        tex->SetStatus(ImTextureStatus_OK);
        return true;
    }

    if (tex->Status == ImTextureStatus_WantDestroy) {
        if (tex->UnusedFrames >= static_cast<int>(m_frameBuffers.size())) {
            u32 slotIndex  = 0U;
            u32 generation = 0U;
            const u64 texId = static_cast<u64>(tex->GetTexID());
            if (DecodeTextureId(texId, slotIndex, generation) && slotIndex < static_cast<u32>(m_textureSlots.size())) {
                const TextureSlot& slot = m_textureSlots[slotIndex];
                if (slot.occupied && slot.isManaged && slot.generation == generation) {
                    m_device->WaitIdle();
                    ReleaseTextureSlot(slotIndex);
                }
            }
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
        return true;
    }
#else
    (void)tex;
#endif
    return true;
}

bool ImGuiRhiRenderer::PrepareFrame(u32 frameIndex, const ImDrawData* drawData) noexcept {
    if (!m_initialized || m_device == nullptr || m_frameBuffers.empty()) {
        return false;
    }
    if (drawData == nullptr) {
        return true;
    }

#if defined(IMGUI_HAS_TEXTURES)
    if (drawData->Textures != nullptr) {
        for (ImTextureData* tex : *drawData->Textures) {
            if (!ProcessImGuiTexture(tex)) {
                return false;
            }
        }
    }
#endif

    if (drawData->TotalVtxCount <= 0 || drawData->TotalIdxCount <= 0) {
        return true;
    }

    const usize requiredVtxBytes = static_cast<usize>(drawData->TotalVtxCount) * sizeof(ImDrawVert);
    const usize requiredIdxBytes = static_cast<usize>(drawData->TotalIdxCount) * sizeof(ImDrawIdx);

    FrameBufferSlot& slot = m_frameBuffers[frameIndex % static_cast<u32>(m_frameBuffers.size())];
    const bool needVtxGrow = !slot.vertexBuffer.IsValid() || slot.vertexCapacityBytes < requiredVtxBytes;
    const bool needIdxGrow = !slot.indexBuffer.IsValid() || slot.indexCapacityBytes < requiredIdxBytes;

    if (needVtxGrow || needIdxGrow) {
        if (slot.vertexBuffer.IsValid() || slot.indexBuffer.IsValid()) {
            m_device->WaitIdle();
        }

        if (needVtxGrow) {
            const usize prevCap = slot.vertexCapacityBytes;
            if (slot.vertexBuffer.IsValid()) {
                m_device->DestroyBuffer(slot.vertexBuffer);
                slot.vertexBuffer        = {};
                slot.vertexCapacityBytes = 0U;
            }
            const usize grown = (prevCap > 0U)
                                    ? (prevCap * 2U)
                                    : kInitialVertexCapacityBytes;
            const usize newCap = std::max(requiredVtxBytes, grown);
            slot.vertexBuffer = m_device->CreateBuffer(RhiBufferDesc{
                newCap,
                RhiBufferUsage::Vertex,
                RhiMemoryUsage::CpuToGpu,
                "ImGuiDynamicVB"
            });
            if (!slot.vertexBuffer.IsValid()) {
                IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to allocate vertex buffer (%zu bytes).", newCap);
                return false;
            }
            slot.vertexCapacityBytes = newCap;
        }

        if (needIdxGrow) {
            const usize prevCap = slot.indexCapacityBytes;
            if (slot.indexBuffer.IsValid()) {
                m_device->DestroyBuffer(slot.indexBuffer);
                slot.indexBuffer        = {};
                slot.indexCapacityBytes = 0U;
            }
            const usize grown = (prevCap > 0U)
                                    ? (prevCap * 2U)
                                    : kInitialIndexCapacityBytes;
            const usize newCap = std::max(requiredIdxBytes, grown);
            slot.indexBuffer = m_device->CreateBuffer(RhiBufferDesc{
                newCap,
                RhiBufferUsage::Index,
                RhiMemoryUsage::CpuToGpu,
                "ImGuiDynamicIB"
            });
            if (!slot.indexBuffer.IsValid()) {
                IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to allocate index buffer (%zu bytes).", newCap);
                return false;
            }
            slot.indexCapacityBytes = newCap;
        }
    }

    m_stagingVertexBytes.resize(requiredVtxBytes);
    m_stagingIndexBytes.resize(requiredIdxBytes);

    usize vtxWriteOffset = 0U;
    usize idxWriteOffset = 0U;
    for (int listIdx = 0; listIdx < drawData->CmdLists.Size; ++listIdx) {
        const ImDrawList* drawList = drawData->CmdLists[listIdx];
        if (drawList == nullptr) {
            continue;
        }
        const usize vtxBytes = static_cast<usize>(drawList->VtxBuffer.Size) * sizeof(ImDrawVert);
        const usize idxBytes = static_cast<usize>(drawList->IdxBuffer.Size) * sizeof(ImDrawIdx);
        if (vtxBytes > 0U) {
            std::memcpy(m_stagingVertexBytes.data() + vtxWriteOffset, drawList->VtxBuffer.Data, vtxBytes);
            vtxWriteOffset += vtxBytes;
        }
        if (idxBytes > 0U) {
            std::memcpy(m_stagingIndexBytes.data() + idxWriteOffset, drawList->IdxBuffer.Data, idxBytes);
            idxWriteOffset += idxBytes;
        }
    }

    if (vtxWriteOffset > 0U &&
        !m_device->UploadBufferData(slot.vertexBuffer, m_stagingVertexBytes.data(), vtxWriteOffset, 0U)) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to upload dynamic vertex buffer.");
        return false;
    }
    if (idxWriteOffset > 0U &&
        !m_device->UploadBufferData(slot.indexBuffer, m_stagingIndexBytes.data(), idxWriteOffset, 0U)) {
        IX_LOG_ERROR("EditorUI", "ImGuiRhiRenderer failed to upload dynamic index buffer.");
        return false;
    }

    return true;
}

void ImGuiRhiRenderer::RenderDrawData(IRhiCommandList& cmd,
                                      u32 frameIndex,
                                      const ImDrawData* drawData) noexcept {
    if (!m_initialized || m_device == nullptr || m_frameBuffers.empty() || drawData == nullptr) {
        return;
    }
    if (drawData->TotalVtxCount <= 0 || drawData->TotalIdxCount <= 0) {
        return;
    }

    const i32 fbWidth  = static_cast<i32>(drawData->DisplaySize.x * drawData->FramebufferScale.x);
    const i32 fbHeight = static_cast<i32>(drawData->DisplaySize.y * drawData->FramebufferScale.y);
    if (fbWidth <= 0 || fbHeight <= 0 || drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f) {
        return;
    }

    const FrameBufferSlot& slot = m_frameBuffers[frameIndex % static_cast<u32>(m_frameBuffers.size())];
    if (!slot.vertexBuffer.IsValid() || !slot.indexBuffer.IsValid()) {
        return;
    }

    ImGuiPushConstants push{};
    push.scaleX     = 2.0f / drawData->DisplaySize.x;
    push.scaleY     = 2.0f / drawData->DisplaySize.y;
    push.translateX = -1.0f - drawData->DisplayPos.x * push.scaleX;
    push.translateY = -1.0f - drawData->DisplayPos.y * push.scaleY;

    const auto bindRenderState = [&]() noexcept {
        cmd.BindPipeline(m_pipeline);
        cmd.BindVertexBuffer(0U, slot.vertexBuffer, 0U);
        cmd.BindIndexBuffer(slot.indexBuffer, 0U, sizeof(ImDrawIdx) == 2U);
        cmd.SetViewport(RhiViewport{
            0.0f, 0.0f,
            static_cast<f32>(fbWidth), static_cast<f32>(fbHeight),
            0.0f, 1.0f
        });
        (void)cmd.PushConstants(m_pipeline,
                                RhiShaderStageFlags::Vertex,
                                0U,
                                static_cast<u32>(sizeof(ImGuiPushConstants)),
                                &push);
    };

    cmd.BeginDebugLabel("ImGuiOverlay", 0.90f, 0.45f, 0.85f, 1.0f);
    bindRenderState();

    const ImVec2 clipOff   = drawData->DisplayPos;
    const ImVec2 clipScale = drawData->FramebufferScale;

    u64 lastTextureId   = 0ULL;
    u32 globalVtxOffset = 0U;
    u32 globalIdxOffset = 0U;

    for (int listIdx = 0; listIdx < drawData->CmdLists.Size; ++listIdx) {
        const ImDrawList* drawList = drawData->CmdLists[listIdx];
        if (drawList == nullptr) {
            continue;
        }

        for (int cmdIdx = 0; cmdIdx < drawList->CmdBuffer.Size; ++cmdIdx) {
            const ImDrawCmd& pcmd = drawList->CmdBuffer[cmdIdx];
            if (pcmd.UserCallback != nullptr) {
                if (pcmd.UserCallback == ImDrawCallback_ResetRenderState) {
                    bindRenderState();
                    lastTextureId = 0ULL;
                } else {
                    pcmd.UserCallback(drawList, &pcmd);
                }
                continue;
            }

            if (pcmd.ElemCount == 0U) {
                continue;
            }

            f32 clipMinX = (pcmd.ClipRect.x - clipOff.x) * clipScale.x;
            f32 clipMinY = (pcmd.ClipRect.y - clipOff.y) * clipScale.y;
            f32 clipMaxX = (pcmd.ClipRect.z - clipOff.x) * clipScale.x;
            f32 clipMaxY = (pcmd.ClipRect.w - clipOff.y) * clipScale.y;

            clipMinX = std::clamp(clipMinX, 0.0f, static_cast<f32>(fbWidth));
            clipMinY = std::clamp(clipMinY, 0.0f, static_cast<f32>(fbHeight));
            clipMaxX = std::clamp(clipMaxX, 0.0f, static_cast<f32>(fbWidth));
            clipMaxY = std::clamp(clipMaxY, 0.0f, static_cast<f32>(fbHeight));

            if (clipMaxX <= clipMinX || clipMaxY <= clipMinY) {
                continue;
            }

            const i32 minX = static_cast<i32>(clipMinX);
            const i32 minY = static_cast<i32>(clipMinY);
            const i32 maxX = static_cast<i32>(clipMaxX);
            const i32 maxY = static_cast<i32>(clipMaxY);
            if (maxX <= minX || maxY <= minY) {
                continue;
            }

            const u64 texId = static_cast<u64>(pcmd.GetTexID());
            if (texId != lastTextureId) {
                const RhiDescriptorSetHandle descSet = ResolveDescriptorSet(texId);
                if (!descSet.IsValid()) {
                    continue;
                }
                if (!cmd.BindDescriptorSet(0U, m_pipeline, descSet)) {
                    continue;
                }
                lastTextureId = texId;
            }

            cmd.SetScissor(RhiRect2D{
                minX,
                minY,
                static_cast<u32>(maxX - minX),
                static_cast<u32>(maxY - minY)
            });

            cmd.DrawIndexed(pcmd.ElemCount,
                            1U,
                            pcmd.IdxOffset + globalIdxOffset,
                            static_cast<i32>(pcmd.VtxOffset + globalVtxOffset),
                            0U);
        }

        globalVtxOffset += static_cast<u32>(drawList->VtxBuffer.Size);
        globalIdxOffset += static_cast<u32>(drawList->IdxBuffer.Size);
    }

    cmd.EndDebugLabel();
}

usize ImGuiRhiRenderer::GetVertexBufferCapacityBytes(u32 frameIndex) const noexcept {
    if (m_frameBuffers.empty()) {
        return 0U;
    }
    return m_frameBuffers[frameIndex % static_cast<u32>(m_frameBuffers.size())].vertexCapacityBytes;
}

usize ImGuiRhiRenderer::GetIndexBufferCapacityBytes(u32 frameIndex) const noexcept {
    if (m_frameBuffers.empty()) {
        return 0U;
    }
    return m_frameBuffers[frameIndex % static_cast<u32>(m_frameBuffers.size())].indexCapacityBytes;
}

} // namespace ixion
