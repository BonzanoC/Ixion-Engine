#pragma once

#include <ixion/engine/Material.h>
#include <ixion/engine/MeshData.h>
#include <ixion/render/BindlessMaterialRegistry.h>
#include <ixion/render/ClusteredLightSystem.h>
#include <ixion/render/IblBuilder.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/ShadowMapPass.h>
#include <ixion/rhi/IRhiDevice.h>

#include <array>
#include <span>
#include <vector>

namespace ixion {

struct ForwardPlusDrawItem {
    RhiBufferHandle        vertexBuffer{};
    RhiBufferHandle        indexBuffer{};
    u32                    indexCount    = 0U;
    bool                   useU16Indices = false;
    RhiDescriptorSetHandle materialSet{};
    ObjectPushConstants    pushConstants{};
    bool                   doubleSided   = false;
};

struct ForwardPlusBindlessDrawItem {
    ObjectPushConstants pushConstants{};
    RhiBufferHandle     vertexBuffer{};
    RhiBufferHandle     indexBuffer{};
    u32                 indexCount    = 0U;
    u32                 materialId    = 0U;
    bool                useU16Indices = false;
    bool                doubleSided   = false;
    u8                  padding[6]{};
};

class ForwardPlusPass {
public:
    ForwardPlusPass() = default;
    ~ForwardPlusPass();

    ForwardPlusPass(const ForwardPlusPass&)            = delete;
    ForwardPlusPass& operator=(const ForwardPlusPass&) = delete;
    ForwardPlusPass(ForwardPlusPass&&)                 = delete;
    ForwardPlusPass& operator=(ForwardPlusPass&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    const ClusteredLightSystem& clusterSystem,
                    std::span<const u32> depthPrepassVertSpirv,
                    std::span<const u32> forwardVertSpirv,
                    std::span<const u32> forwardFragSpirv,
                    RhiFormat colorFormat = RhiFormat::RGBA16_FLOAT,
                    RhiFormat depthFormat = RhiFormat::D32_FLOAT) noexcept;

    bool InitializeBindlessIbl(RhiDescriptorSetLayoutHandle bindlessMaterialLayout,
                               std::span<const u32> bindlessVertSpirv,
                               std::span<const u32> bindlessFragSpirv,
                               RhiDescriptorSetLayoutHandle shadowSetLayout = {}) noexcept;

    bool BindIblResources(const IblResources& ibl,
                          f32 intensity = 1.0f,
                          bool enabled = true) noexcept;

    void Shutdown() noexcept;

    bool AddToRenderGraph(RenderGraph& graph,
                          u32 frameIndex,
                          const SceneUniformData& sceneUbo,
                          const ClusteredPassHandles& clusterHandles,
                          RgTextureHandle hdrColorTarget,
                          RgTextureHandle depthTarget,
                          std::span<const ForwardPlusDrawItem> drawItems,
                          bool enableDepthPrepass,
                          RhiClearColor clearColor = {}) noexcept;

    bool AddBindlessToRenderGraph(RenderGraph& graph,
                                  u32 frameIndex,
                                  const SceneUniformData& sceneUbo,
                                  const ClusteredPassHandles& clusterHandles,
                                  const BindlessMaterialRegistry& materials,
                                  RgTextureHandle hdrColorTarget,
                                  RgTextureHandle depthTarget,
                                  std::span<const ForwardPlusBindlessDrawItem> drawItems,
                                  bool enableDepthPrepass,
                                  RhiClearColor clearColor = {},
                                  const ShadowMapPass* shadowPass = nullptr,
                                  RgTextureHandle shadowMapHandle = {},
                                  bool wireframe = false) noexcept;

    bool IsInitialized() const noexcept { return m_initialized; }
    bool IsBindlessIblInitialized() const noexcept { return m_bindlessInitialized; }
    bool SupportsWireframe() const noexcept { return m_bindlessWireframePipeline.IsValid(); }

    RhiDescriptorSetLayoutHandle GetSceneSetLayout() const noexcept { return m_sceneSetLayout; }
    RhiDescriptorSetLayoutHandle GetMaterialSetLayout() const noexcept { return m_materialSetLayout; }
    RhiDescriptorSetLayoutHandle GetIblSetLayout() const noexcept { return m_iblSetLayout; }

private:
    IRhiDevice* m_device              = nullptr;
    bool        m_initialized         = false;
    bool        m_bindlessInitialized = false;
    bool        m_iblBound            = false;
    RhiFormat   m_colorFormat         = RhiFormat::RGBA16_FLOAT;
    RhiFormat   m_depthFormat         = RhiFormat::D32_FLOAT;

    RhiShaderHandle m_depthPrepassVertShader{};
    RhiShaderHandle m_forwardVertShader{};
    RhiShaderHandle m_forwardFragShader{};
    RhiShaderHandle m_bindlessVertShader{};
    RhiShaderHandle m_bindlessFragShader{};

    RhiDescriptorSetLayoutHandle m_sceneSetLayout{};
    RhiDescriptorSetLayoutHandle m_materialSetLayout{};
    RhiDescriptorSetLayoutHandle m_iblSetLayout{};

    RhiPipelineHandle m_depthPrepassPipeline{};
    RhiPipelineHandle m_depthPrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_opaquePrepassPipeline{};
    RhiPipelineHandle m_opaquePrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_opaqueDirectPipeline{};
    RhiPipelineHandle m_opaqueDirectDoubleSidedPipeline{};

    RhiPipelineHandle m_bindlessPrepassPipeline{};
    RhiPipelineHandle m_bindlessPrepassDoubleSidedPipeline{};
    RhiPipelineHandle m_bindlessDirectPipeline{};
    RhiPipelineHandle m_bindlessDirectDoubleSidedPipeline{};
    RhiPipelineHandle m_bindlessWireframePipeline{};

    RhiBufferHandle        m_iblParamsUbo{};
    RhiDescriptorSetHandle m_iblDescriptorSet{};

    // Fallback Set 3 (disabled CSM) for M5-5 callers or frames without ShadowMapPass
    RhiDescriptorSetLayoutHandle m_ownedFallbackShadowLayout{};
    RhiTextureHandle             m_fallbackShadowMap{};
    RhiSamplerHandle             m_fallbackShadowSampler{};
    RhiBufferHandle              m_fallbackShadowUbo{};
    RhiDescriptorSetHandle       m_fallbackShadowSet{};

    std::array<RhiBufferHandle, kRgMaxFramesInFlight>                          m_sceneUbo{};
    std::array<RhiDescriptorSetHandle, kRgMaxFramesInFlight>                   m_sceneSets{};
    std::array<std::vector<ForwardPlusDrawItem>, kRgMaxFramesInFlight>         m_frameDrawItems{};
    std::array<std::vector<ForwardPlusBindlessDrawItem>, kRgMaxFramesInFlight> m_frameBindlessDrawItems{};
};

} // namespace ixion
