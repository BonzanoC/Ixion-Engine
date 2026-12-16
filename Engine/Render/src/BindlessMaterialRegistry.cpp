#include <ixion/render/BindlessMaterialRegistry.h>

#include <ixion/core/Log.h>

#include <algorithm>

namespace ixion {

BindlessMaterialRegistry::~BindlessMaterialRegistry() {
    Shutdown();
}

bool BindlessMaterialRegistry::Initialize(IRhiDevice& device, u32 maxMaterials) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    if (maxMaterials == 0U) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "Initialize rejected maxMaterials == 0.");
        return false;
    }

    if (device.GetBackend() == RhiBackend::Vulkan) {
        const GpuCapabilities& caps = device.GetGpuCapabilities();
        if (!caps.supportsBindless || caps.maxBindlessTextures < 16U) {
            IX_LOG_WARN("BindlessMaterialRegistry",
                        "GPU does not meet bindless requirements (supports=%s, maxTextures=%u).",
                        caps.supportsBindless ? "yes" : "no",
                        caps.maxBindlessTextures);
            return false;
        }
        m_maxTextures = std::min(caps.maxBindlessTextures, kDefaultMaxBindlessTextures);
    } else {
        m_maxTextures = kDefaultMaxBindlessTextures;
    }

    m_device       = &device;
    m_maxMaterials = maxMaterials;

    RhiSamplerDesc samplerDesc{};
    samplerDesc.minFilter     = RhiFilterMode::Linear;
    samplerDesc.magFilter     = RhiFilterMode::Linear;
    samplerDesc.addressU      = RhiAddressMode::Repeat;
    samplerDesc.addressV      = RhiAddressMode::Repeat;
    samplerDesc.addressW      = RhiAddressMode::Repeat;
    samplerDesc.maxAnisotropy = 8.0f;
    samplerDesc.debugName     = "BindlessDefaultSampler";
    m_defaultSampler = device.CreateSampler(samplerDesc);

    m_materialBuffer = device.CreateBuffer(RhiBufferDesc{
        static_cast<usize>(m_maxMaterials) * sizeof(GpuBindlessMaterialData),
        RhiBufferUsage::Storage,
        RhiMemoryUsage::CpuToGpu,
        "BindlessMaterialsSSBO"
    });

    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount        = 2U;
    layoutDesc.updateAfterBindPool = true;
    layoutDesc.debugName           = "BindlessMaterialSetLayout";
    layoutDesc.bindings[0]         = RhiDescriptorBinding{
        0U,
        RhiDescriptorType::CombinedImageSampler,
        m_maxTextures,
        RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::PartiallyBound | RhiDescriptorBindingFlags::UpdateAfterBind
    };
    layoutDesc.bindings[1] = RhiDescriptorBinding{
        1U,
        RhiDescriptorType::StorageBuffer,
        1U,
        RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::None
    };

    m_layout        = device.CreateDescriptorSetLayout(layoutDesc);
    m_descriptorSet = device.CreateDescriptorSet(m_layout);

    if (!m_defaultSampler.IsValid() || !m_materialBuffer.IsValid() ||
        !m_layout.IsValid() || !m_descriptorSet.IsValid()) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "Failed to create bindless RHI resources.");
        Shutdown();
        return false;
    }

    RhiDescriptorWrite matBufWrite{};
    matBufWrite.set     = m_descriptorSet;
    matBufWrite.binding = 1U;
    matBufWrite.type    = RhiDescriptorType::StorageBuffer;
    matBufWrite.buffer  = m_materialBuffer;
    if (!device.UpdateDescriptorSet(matBufWrite)) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "Failed to bind material SSBO into bindless descriptor set.");
        Shutdown();
        return false;
    }

    m_textures.reserve(32U);
    m_materials.reserve(std::min(m_maxMaterials, 64U));
    m_initialized = true;

    // Register permanent fallback textures at slots 0..3
    const ImageData whiteImg  = CreateDefaultWhiteImage();
    const ImageData normalImg = CreateDefaultFlatNormalImage();
    const ImageData mrImg     = CreateDefaultMetallicRoughnessImage();
    const ImageData blackImg  = CreateSolidColorImage(0U, 0U, 0U, 255U);

    const u32 slotWhite  = CreateAndRegisterTexture(whiteImg, RhiFormat::RGBA8_SRGB, "BindlessFallbackWhite");
    const u32 slotNormal = CreateAndRegisterTexture(normalImg, RhiFormat::RGBA8_UNORM, "BindlessFallbackNormal");
    const u32 slotMr     = CreateAndRegisterTexture(mrImg, RhiFormat::RGBA8_UNORM, "BindlessFallbackMR");
    const u32 slotBlack  = CreateAndRegisterTexture(blackImg, RhiFormat::RGBA8_SRGB, "BindlessFallbackBlack");

    if (slotWhite != kDefaultWhiteSlot ||
        slotNormal != kDefaultFlatNormalSlot ||
        slotMr != kDefaultMetallicRoughnessSlot ||
        slotBlack != kDefaultBlackSlot) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "Failed to register permanent fallback texture slots 0..3.");
        Shutdown();
        return false;
    }

    return true;
}

void BindlessMaterialRegistry::Shutdown() noexcept {
    if (m_device != nullptr) {
        for (TextureSlotEntry& entry : m_textures) {
            if (entry.owned && entry.handle.IsValid()) {
                m_device->DestroyTexture(entry.handle);
                entry.handle = {};
            }
        }
        if (m_descriptorSet.IsValid()) {
            m_device->DestroyDescriptorSet(m_descriptorSet);
            m_descriptorSet = {};
        }
        if (m_layout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_layout);
            m_layout = {};
        }
        if (m_materialBuffer.IsValid()) {
            m_device->DestroyBuffer(m_materialBuffer);
            m_materialBuffer = {};
        }
        if (m_defaultSampler.IsValid()) {
            m_device->DestroySampler(m_defaultSampler);
            m_defaultSampler = {};
        }
    }

    m_textures.clear();
    m_materials.clear();
    m_device       = nullptr;
    m_initialized  = false;
    m_maxTextures  = 0U;
    m_maxMaterials = 0U;
}

u32 BindlessMaterialRegistry::RegisterTexture(RhiTextureHandle texture, bool takeOwnership) noexcept {
    if (!m_initialized || m_device == nullptr || !texture.IsValid()) {
        return kInvalidBindlessSlot;
    }
    if (m_textures.size() >= static_cast<usize>(m_maxTextures)) {
        IX_LOG_ERROR("BindlessMaterialRegistry",
                     "Bindless texture table full (%u/%u).",
                     static_cast<u32>(m_textures.size()), m_maxTextures);
        return kInvalidBindlessSlot;
    }

    const u32 slot = static_cast<u32>(m_textures.size());

    RhiDescriptorWrite texWrite{};
    texWrite.set          = m_descriptorSet;
    texWrite.binding      = 0U;
    texWrite.arrayElement = slot;
    texWrite.type         = RhiDescriptorType::CombinedImageSampler;
    texWrite.texture      = texture;
    texWrite.sampler      = m_defaultSampler;

    if (!m_device->UpdateDescriptorSet(texWrite)) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "UpdateDescriptorSet failed for bindless slot %u.", slot);
        return kInvalidBindlessSlot;
    }

    m_textures.push_back(TextureSlotEntry{texture, takeOwnership});
    return slot;
}

u32 BindlessMaterialRegistry::CreateAndRegisterTexture(const ImageData& image,
                                                       RhiFormat format,
                                                       const char* debugName) noexcept {
    if (!m_initialized || m_device == nullptr || !image.IsValid()) {
        return kInvalidBindlessSlot;
    }
    if (m_textures.size() >= static_cast<usize>(m_maxTextures)) {
        return kInvalidBindlessSlot;
    }

    const RhiTextureHandle tex = m_device->CreateTexture(RhiTextureDesc{
        image.width,
        image.height,
        1U,
        format,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        debugName != nullptr ? debugName : "BindlessTexture"
    });
    if (!tex.IsValid()) {
        return kInvalidBindlessSlot;
    }

    if (!m_device->UploadTextureData(tex,
                                     image.pixels.data(),
                                     image.pixels.size(),
                                     image.width,
                                     image.height,
                                     format)) {
        m_device->DestroyTexture(tex);
        return kInvalidBindlessSlot;
    }

    const u32 slot = RegisterTexture(tex, true);
    if (slot == kInvalidBindlessSlot) {
        m_device->DestroyTexture(tex);
    }
    return slot;
}

GpuBindlessMaterialData BindlessMaterialRegistry::PackBindlessMaterial(const MaterialData& material,
                                                                       u32 baseColorSlot,
                                                                       u32 normalSlot,
                                                                       u32 mrSlot,
                                                                       u32 emissiveSlot,
                                                                       u32 occlusionSlot) const noexcept {
    MaterialData clean = material;
    clean.Sanitize();

    MaterialFlags flags = MaterialFlags::None;
    if (baseColorSlot != kDefaultWhiteSlot) {
        flags = flags | MaterialFlags::HasBaseColorMap;
    }
    if (normalSlot != kDefaultFlatNormalSlot) {
        flags = flags | MaterialFlags::HasNormalMap;
    }
    if (mrSlot != kDefaultMetallicRoughnessSlot) {
        flags = flags | MaterialFlags::HasMetallicRoughnessMap;
    }
    if (emissiveSlot != kDefaultWhiteSlot) {
        flags = flags | MaterialFlags::HasEmissiveMap;
    }
    if (occlusionSlot != kDefaultWhiteSlot) {
        flags = flags | MaterialFlags::HasOcclusionMap;
    }
    if (clean.doubleSided) {
        flags = flags | MaterialFlags::DoubleSided;
    }
    if (clean.alphaMode == MaterialAlphaMode::Mask) {
        flags = flags | MaterialFlags::AlphaMask;
    }
    if (clean.debugLambert) {
        flags = flags | MaterialFlags::DebugLambert;
    }

    GpuBindlessMaterialData gpu{};
    gpu.baseColorFactor = clean.baseColorFactor;
    gpu.emissiveFactorAndOcclusionStrength = Vec4{
        clean.emissiveFactor.x,
        clean.emissiveFactor.y,
        clean.emissiveFactor.z,
        clean.occlusionStrength
    };
    gpu.metallicFactor            = clean.metallicFactor;
    gpu.roughnessFactor           = clean.roughnessFactor;
    gpu.alphaCutoff               = clean.alphaCutoff;
    gpu.flags                     = static_cast<u32>(flags);
    gpu.baseColorTexIndex         = baseColorSlot;
    gpu.normalTexIndex            = normalSlot;
    gpu.metallicRoughnessTexIndex = mrSlot;
    gpu.emissiveTexIndex          = emissiveSlot;
    gpu.occlusionTexIndex         = occlusionSlot;
    return gpu;
}

u32 BindlessMaterialRegistry::RegisterMaterial(const MaterialData& material,
                                               u32 baseColorSlot,
                                               u32 normalSlot,
                                               u32 mrSlot,
                                               u32 emissiveSlot,
                                               u32 occlusionSlot) noexcept {
    if (!m_initialized || m_device == nullptr) {
        return kInvalidBindlessSlot;
    }
    if (m_materials.size() >= static_cast<usize>(m_maxMaterials)) {
        IX_LOG_ERROR("BindlessMaterialRegistry",
                     "Material registry full (%u/%u).",
                     static_cast<u32>(m_materials.size()), m_maxMaterials);
        return kInvalidBindlessSlot;
    }

    const u32 texCount = static_cast<u32>(m_textures.size());
    if (baseColorSlot >= texCount || normalSlot >= texCount || mrSlot >= texCount ||
        emissiveSlot >= texCount || occlusionSlot >= texCount) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "RegisterMaterial rejected out-of-range texture slot.");
        return kInvalidBindlessSlot;
    }

    const u32 materialId = static_cast<u32>(m_materials.size());
    const GpuBindlessMaterialData packed =
        PackBindlessMaterial(material, baseColorSlot, normalSlot, mrSlot, emissiveSlot, occlusionSlot);

    const usize offsetBytes = static_cast<usize>(materialId) * sizeof(GpuBindlessMaterialData);
    if (!m_device->UploadBufferData(m_materialBuffer, &packed, sizeof(GpuBindlessMaterialData), offsetBytes)) {
        IX_LOG_ERROR("BindlessMaterialRegistry", "UploadBufferData failed for materialId=%u.", materialId);
        return kInvalidBindlessSlot;
    }

    m_materials.push_back(packed);
    return materialId;
}

bool BindlessMaterialRegistry::UpdateMaterial(u32 materialId,
                                              const MaterialData& material,
                                              u32 baseColorSlot,
                                              u32 normalSlot,
                                              u32 mrSlot,
                                              u32 emissiveSlot,
                                              u32 occlusionSlot) noexcept {
    if (!m_initialized || m_device == nullptr || materialId >= static_cast<u32>(m_materials.size())) {
        return false;
    }

    const u32 texCount = static_cast<u32>(m_textures.size());
    if (baseColorSlot >= texCount || normalSlot >= texCount || mrSlot >= texCount ||
        emissiveSlot >= texCount || occlusionSlot >= texCount) {
        return false;
    }

    const GpuBindlessMaterialData packed =
        PackBindlessMaterial(material, baseColorSlot, normalSlot, mrSlot, emissiveSlot, occlusionSlot);
    const usize offsetBytes = static_cast<usize>(materialId) * sizeof(GpuBindlessMaterialData);
    if (!m_device->UploadBufferData(m_materialBuffer, &packed, sizeof(GpuBindlessMaterialData), offsetBytes)) {
        return false;
    }

    m_materials[materialId] = packed;
    return true;
}

} // namespace ixion
