#pragma once

#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshData.h>
#include <ixion/rhi/IRhiDevice.h>

#include <vector>

namespace ixion {

constexpr u32 kInvalidBindlessSlot  = 0xFFFFFFFFU;
constexpr u32 kMaxBindlessMaterials = 256U;

struct alignas(16) GpuBindlessMaterialData {
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};                     // offset 0
    Vec4 emissiveFactorAndOcclusionStrength{0.0f, 0.0f, 0.0f, 1.0f};  // offset 16: rgb = emissive, w = occlusionStrength
    f32  metallicFactor            = 0.0f;                            // offset 32
    f32  roughnessFactor           = 0.5f;                            // offset 36
    f32  alphaCutoff               = 0.5f;                            // offset 40
    u32  flags                     = 0U;                              // offset 44 (same bits as MaterialFlags)
    u32  baseColorTexIndex         = 0U;                              // offset 48
    u32  normalTexIndex            = 1U;                              // offset 52
    u32  metallicRoughnessTexIndex = 2U;                              // offset 56
    u32  emissiveTexIndex          = 0U;                              // offset 60
    u32  occlusionTexIndex         = 0U;                              // offset 64
    u32  pad0                      = 0U;                              // offset 68
    u32  pad1                      = 0U;                              // offset 72
    u32  pad2                      = 0U;                              // offset 76
};

static_assert(sizeof(GpuBindlessMaterialData) == 80 && alignof(GpuBindlessMaterialData) == 16,
              "Unexpected GpuBindlessMaterialData layout");

class BindlessMaterialRegistry {
public:
    static constexpr u32 kDefaultWhiteSlot             = 0U;
    static constexpr u32 kDefaultFlatNormalSlot        = 1U;
    static constexpr u32 kDefaultMetallicRoughnessSlot = 2U;
    static constexpr u32 kDefaultBlackSlot             = 3U;

    BindlessMaterialRegistry() = default;
    ~BindlessMaterialRegistry();

    BindlessMaterialRegistry(const BindlessMaterialRegistry&)            = delete;
    BindlessMaterialRegistry& operator=(const BindlessMaterialRegistry&) = delete;
    BindlessMaterialRegistry(BindlessMaterialRegistry&&)                 = delete;
    BindlessMaterialRegistry& operator=(BindlessMaterialRegistry&&)      = delete;

    bool Initialize(IRhiDevice& device, u32 maxMaterials = kMaxBindlessMaterials) noexcept;
    void Shutdown() noexcept;

    u32 RegisterTexture(RhiTextureHandle texture, bool takeOwnership = false) noexcept;
    u32 CreateAndRegisterTexture(const ImageData& image,
                                 RhiFormat format,
                                 const char* debugName = nullptr) noexcept;

    u32 RegisterMaterial(const MaterialData& material,
                         u32 baseColorSlot = kDefaultWhiteSlot,
                         u32 normalSlot    = kDefaultFlatNormalSlot,
                         u32 mrSlot        = kDefaultMetallicRoughnessSlot,
                         u32 emissiveSlot  = kDefaultWhiteSlot,
                         u32 occlusionSlot = kDefaultWhiteSlot) noexcept;

    bool UpdateMaterial(u32 materialId,
                        const MaterialData& material,
                        u32 baseColorSlot = kDefaultWhiteSlot,
                        u32 normalSlot    = kDefaultFlatNormalSlot,
                        u32 mrSlot        = kDefaultMetallicRoughnessSlot,
                        u32 emissiveSlot  = kDefaultWhiteSlot,
                        u32 occlusionSlot = kDefaultWhiteSlot) noexcept;

    bool                         IsInitialized() const noexcept { return m_initialized; }
    RhiDescriptorSetLayoutHandle GetLayout() const noexcept { return m_layout; }
    RhiDescriptorSetHandle       GetDescriptorSet() const noexcept { return m_descriptorSet; }
    RhiBufferHandle              GetMaterialBuffer() const noexcept { return m_materialBuffer; }
    u32                          GetMaxTextures() const noexcept { return m_maxTextures; }
    u32                          GetRegisteredTextureCount() const noexcept {
        return static_cast<u32>(m_textures.size());
    }
    u32                          GetRegisteredMaterialCount() const noexcept {
        return static_cast<u32>(m_materials.size());
    }

private:
    struct TextureSlotEntry {
        RhiTextureHandle handle{};
        bool             owned = false;
    };

    GpuBindlessMaterialData PackBindlessMaterial(const MaterialData& material,
                                                 u32 baseColorSlot,
                                                 u32 normalSlot,
                                                 u32 mrSlot,
                                                 u32 emissiveSlot,
                                                 u32 occlusionSlot) const noexcept;

    IRhiDevice*                  m_device       = nullptr;
    bool                         m_initialized  = false;
    u32                          m_maxTextures  = 0U;
    u32                          m_maxMaterials = 0U;

    RhiSamplerHandle             m_defaultSampler{};
    RhiBufferHandle              m_materialBuffer{};
    RhiDescriptorSetLayoutHandle m_layout{};
    RhiDescriptorSetHandle       m_descriptorSet{};

    std::vector<TextureSlotEntry>        m_textures{};
    std::vector<GpuBindlessMaterialData> m_materials{};
};

} // namespace ixion
