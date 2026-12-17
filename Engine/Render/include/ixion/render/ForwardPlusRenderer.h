#pragma once

#include <ixion/core/Capabilities.h>
#include <ixion/core/MathTypes.h>
#include <ixion/core/Types.h>
#include <ixion/engine/AssetLoader.h>
#include <ixion/engine/Camera.h>
#include <ixion/engine/Light.h>
#include <ixion/engine/Material.h>
#include <ixion/engine/MeshData.h>
#include <ixion/engine/PakArchive.h>
#include <ixion/engine/Scene.h>
#include <ixion/render/BindlessMaterialRegistry.h>
#include <ixion/render/ClusteredLightSystem.h>
#include <ixion/render/ForwardPlusPass.h>
#include <ixion/render/IblBuilder.h>
#include <ixion/render/PostProcessPass.h>
#include <ixion/render/RenderGraph.h>
#include <ixion/render/ShadowMapPass.h>
#include <ixion/rhi/IRhiCommandList.h>
#include <ixion/rhi/IRhiDevice.h>
#include <ixion/rhi/IRhiSwapchain.h>

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ixion {

struct ForwardPlusShaderBytecode {
    std::span<const u32> clusterBuild{};
    std::span<const u32> clusterCull{};
    std::span<const u32> depthPrepassVert{};
    std::span<const u32> forwardPlusVert{};
    std::span<const u32> forwardPlusFrag{};
    std::span<const u32> forwardPlusBindlessVert{};
    std::span<const u32> forwardPlusBindlessFrag{};
    std::span<const u32> iblBrdfLut{};
    std::span<const u32> iblEquirectToCube{};
    std::span<const u32> iblIrradiance{};
    std::span<const u32> iblPrefilter{};
    std::span<const u32> shadowDepthVert{};
    std::span<const u32> bloomDownsample{};
    std::span<const u32> bloomUpsample{};
    std::span<const u32> tonemapVert{};
    std::span<const u32> tonemapFrag{};

    bool IsValid() const noexcept {
        return !clusterBuild.empty() &&
               !clusterCull.empty() &&
               !depthPrepassVert.empty() &&
               !forwardPlusVert.empty() &&
               !forwardPlusFrag.empty() &&
               !forwardPlusBindlessVert.empty() &&
               !forwardPlusBindlessFrag.empty() &&
               !iblBrdfLut.empty() &&
               !iblEquirectToCube.empty() &&
               !iblIrradiance.empty() &&
               !iblPrefilter.empty() &&
               !shadowDepthVert.empty() &&
               !bloomDownsample.empty() &&
               !bloomUpsample.empty() &&
               !tonemapVert.empty() &&
               !tonemapFrag.empty();
    }
};

struct ForwardPlusShaderStorage {
    std::vector<u32> clusterBuild{};
    std::vector<u32> clusterCull{};
    std::vector<u32> depthPrepassVert{};
    std::vector<u32> forwardPlusVert{};
    std::vector<u32> forwardPlusFrag{};
    std::vector<u32> forwardPlusBindlessVert{};
    std::vector<u32> forwardPlusBindlessFrag{};
    std::vector<u32> iblBrdfLut{};
    std::vector<u32> iblEquirectToCube{};
    std::vector<u32> iblIrradiance{};
    std::vector<u32> iblPrefilter{};
    std::vector<u32> shadowDepthVert{};
    std::vector<u32> bloomDownsample{};
    std::vector<u32> bloomUpsample{};
    std::vector<u32> tonemapVert{};
    std::vector<u32> tonemapFrag{};

    ForwardPlusShaderBytecode View() const noexcept {
        return ForwardPlusShaderBytecode{
            clusterBuild,
            clusterCull,
            depthPrepassVert,
            forwardPlusVert,
            forwardPlusFrag,
            forwardPlusBindlessVert,
            forwardPlusBindlessFrag,
            iblBrdfLut,
            iblEquirectToCube,
            iblIrradiance,
            iblPrefilter,
            shadowDepthVert,
            bloomDownsample,
            bloomUpsample,
            tonemapVert,
            tonemapFrag
        };
    }

    bool IsValid() const noexcept { return View().IsValid(); }
};

bool LoadForwardPlusShadersFromDirectory(const std::filesystem::path& shaderDir,
                                         ForwardPlusShaderStorage& outStorage,
                                         std::string* outError = nullptr) noexcept;

RhiFormat ToRhiFormat(IxTexPixelFormat format) noexcept;

enum class ProceduralTextureKind : u8 {
    None = 0,
    Checkerboard
};

struct ForwardPlusRendererConfig {
    u32          width               = 1280U;
    u32          height              = 720U;
    RhiFormat    outputFormat        = RhiFormat::BGRA8_SRGB;
    TierPolicy   tierPolicy{};
    u32          maxMaterials        = kMaxBindlessMaterials;
    u32          bloomMipCount       = 5U;
    IblBuildDesc iblDesc{};
    bool         enableGpuTimestamps = true;
};

struct ForwardPlusFrameConfig {
    ForwardPlusDebugMode debugMode            = ForwardPlusDebugMode::Pbr;
    ShadowSettings       shadows{};
    PostProcessSettings  postProcess{};
    Vec3                 fallbackSunDirection{0.4f, 0.8f, 0.4f};
    Vec3                 fallbackSunColor{1.0f, 0.97f, 0.92f};
    f32                  fallbackSunIntensity = 3.0f;
    f32                  ambientStrength      = 0.08f;
    f32                  iblIntensity         = 1.0f;
    bool                 enableIbl            = true;
    bool                 enableDepthPrepass   = true;
    bool                 enableFrustumCulling = true;
    f32                  timeSeconds          = 0.0f;
    RhiClearColor        clearColor{0.02f, 0.025f, 0.035f, 1.0f};
    bool                 wireframe            = false;
};

struct ForwardPlusFrameMetrics {
    u32                       submittedMeshes     = 0U;
    u32                       culledMeshes        = 0U;
    u32                       shadowCasters       = 0U;
    u32                       activeLocalLights   = 0U;
    u32                       executedGraphPasses = 0U;
    u32                       culledGraphPasses   = 0U;
    f64                       totalGpuTimeMs      = 0.0;
    std::vector<RgPassTiming> passTimings{};
};

struct GltfUploadResult {
    u32  uploadedMeshes    = 0U;
    u32  uploadedMaterials = 0U;
    u32  uploadedTextures  = 0U;
    bool success           = false;
};

class ForwardPlusRenderer {
public:
    ForwardPlusRenderer() = default;
    ~ForwardPlusRenderer();

    ForwardPlusRenderer(const ForwardPlusRenderer&)            = delete;
    ForwardPlusRenderer& operator=(const ForwardPlusRenderer&) = delete;
    ForwardPlusRenderer(ForwardPlusRenderer&&)                 = delete;
    ForwardPlusRenderer& operator=(ForwardPlusRenderer&&)      = delete;

    bool Initialize(IRhiDevice& device,
                    const ForwardPlusRendererConfig& config,
                    const ForwardPlusShaderBytecode& shaders) noexcept;

    void Shutdown() noexcept;

    bool OnResize(u32 newWidth, u32 newHeight) noexcept;

    u32 RegisterMesh(const MeshData& mesh) noexcept;
    u32 RegisterBakedMesh(const BakedMeshView& meshView) noexcept;

    u32 RegisterTexture(const ImageData& image,
                        RhiFormat format,
                        const char* debugName = nullptr) noexcept;

    u32 RegisterBakedTexture(const BakedTextureView& texView,
                             const TierPolicy& policy,
                             const char* debugName = nullptr,
                             u32* outAppliedMipSkip = nullptr) noexcept;

    u32 RegisterMaterial(const MaterialData& material,
                         u32 baseColorSlot = BindlessMaterialRegistry::kDefaultWhiteSlot,
                         u32 normalSlot    = BindlessMaterialRegistry::kDefaultFlatNormalSlot,
                         u32 mrSlot        = BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
                         u32 emissiveSlot  = BindlessMaterialRegistry::kDefaultWhiteSlot,
                         u32 occlusionSlot = BindlessMaterialRegistry::kDefaultWhiteSlot) noexcept;

    const MaterialData*   GetMaterialData(u32 materialAssetId) const noexcept;
    bool                  UpdateMaterial(u32 materialAssetId, const MaterialData& material) noexcept;
    bool                  SetMaterialProceduralTexture(u32 materialAssetId, ProceduralTextureKind kind) noexcept;
    ProceduralTextureKind GetMaterialProceduralTexture(u32 materialAssetId) const noexcept;

    GltfUploadResult UploadGltfSceneAssets(const GltfSceneData& gltfScene) noexcept;
    GltfUploadResult UploadBakedPakScene(const PakArchive& pak,
                                         const TierPolicy& policy,
                                         u32* outTotalMipSkips = nullptr) noexcept;

    bool SetEnvironmentHdr(const HdrImageData& hdrImage) noexcept;

    bool RenderToSwapchain(IRhiCommandList& cmd,
                           IRhiSwapchain& swapchain,
                           u32 swapchainImageIndex,
                           const Scene& scene,
                           const Camera& camera,
                           const ForwardPlusFrameConfig& config) noexcept;

    bool RenderToTexture(IRhiCommandList& cmd,
                         u32 frameIndex,
                         RhiTextureHandle targetColor,
                         const RhiTextureDesc& targetDesc,
                         RhiTextureLayout initialLayout,
                         RhiTextureLayout finalLayout,
                         const Scene& scene,
                         const Camera& camera,
                         const ForwardPlusFrameConfig& config) noexcept;

    bool CollectFrameMetrics(u32 completedFrameIndex,
                             ForwardPlusFrameMetrics& outMetrics) noexcept;

    bool              IsInitialized() const noexcept { return m_initialized; }
    bool              SupportsWireframe() const noexcept { return m_forwardPlusPass.SupportsWireframe(); }
    u32               GetWidth() const noexcept { return m_width; }
    u32               GetHeight() const noexcept { return m_height; }
    u32               GetMeshCount() const noexcept { return static_cast<u32>(m_meshes.size()); }
    u32               GetMaterialCount() const noexcept { return m_materials.GetRegisteredMaterialCount(); }
    u32               GetTextureCount() const noexcept { return m_materials.GetRegisteredTextureCount(); }
    const TierPolicy& GetTierPolicy() const noexcept { return m_tierPolicy; }

private:
    struct GpuMeshEntry {
        RhiBufferHandle vertexBuffer{};
        RhiBufferHandle indexBuffer{};
        u32             indexCount = 0U;
        AABB            localBounds{};
    };

    struct FrameCpuStats {
        u32 submittedMeshes     = 0U;
        u32 culledMeshes        = 0U;
        u32 shadowCasters       = 0U;
        u32 activeLocalLights   = 0U;
        u32 executedGraphPasses = 0U;
        u32 culledGraphPasses   = 0U;
    };

    struct TargetBinding {
        bool             isSwapchain         = false;
        IRhiSwapchain*   swapchain           = nullptr;
        u32              swapchainImageIndex = 0U;
        RhiTextureHandle texture{};
        RhiTextureDesc   textureDesc{};
        RhiTextureLayout initialLayout       = RhiTextureLayout::Undefined;
        RhiTextureLayout finalLayout         = RhiTextureLayout::Undefined;
    };

    bool CreateHdrTargets() noexcept;
    void DestroyHdrTargets() noexcept;

    bool RenderFrameInternal(IRhiCommandList& cmd,
                             u32 frameIndex,
                             const TargetBinding& target,
                             const Scene& scene,
                             const Camera& camera,
                             const ForwardPlusFrameConfig& config) noexcept;

    IRhiDevice*  m_device              = nullptr;
    bool         m_initialized         = false;
    u32          m_width               = 0U;
    u32          m_height              = 0U;
    RhiFormat    m_outputFormat        = RhiFormat::BGRA8_SRGB;
    TierPolicy   m_tierPolicy{};
    IblBuildDesc m_iblDesc{};
    bool         m_enableGpuTimestamps = true;
    bool         m_lastIblEnabled      = true;
    f32          m_lastIblIntensity    = 1.0f;

    std::unique_ptr<RenderGraph> m_renderGraph{};
    ClusteredLightSystem         m_clusterSystem{};
    BindlessMaterialRegistry     m_materials{};
    ShadowMapPass                m_shadowPass{};
    ForwardPlusPass              m_forwardPlusPass{};
    PostProcessPass              m_postProcess{};
    IblResources                 m_iblResources{};

    // Cached IBL compute shader bytecode for runtime SetEnvironmentHdr()
    std::vector<u32> m_iblBrdfSpirv{};
    std::vector<u32> m_iblEquirectSpirv{};
    std::vector<u32> m_iblIrradianceSpirv{};
    std::vector<u32> m_iblPrefilterSpirv{};

    // Per-frame-in-flight HDR targets (imported in RenderGraph so descriptor sets never mutate in flight)
    std::array<RhiTextureHandle, kRgMaxFramesInFlight> m_hdrColor{};
    std::array<FrameCpuStats, kRgMaxFramesInFlight>    m_frameCpuStats{};

    struct RegisteredMaterialRecord {
        MaterialData          data{};
        u32                   baseColorSlot     = BindlessMaterialRegistry::kDefaultWhiteSlot;
        u32                   normalSlot        = BindlessMaterialRegistry::kDefaultFlatNormalSlot;
        u32                   mrSlot            = BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot;
        u32                   emissiveSlot      = BindlessMaterialRegistry::kDefaultWhiteSlot;
        u32                   occlusionSlot     = BindlessMaterialRegistry::kDefaultWhiteSlot;
        ProceduralTextureKind proceduralTexture = ProceduralTextureKind::None;
    };

    std::vector<GpuMeshEntry>             m_meshes{};
    std::vector<RegisteredMaterialRecord> m_materialRecords{};

    // Reusable per-frame scratch vectors (zero heap allocations in steady state)
    std::vector<GpuLightData>                m_localLightsScratch{};
    std::vector<ForwardPlusBindlessDrawItem> m_drawItemsScratch{};
    std::vector<ShadowDrawItem>              m_shadowItemsScratch{};
};

} // namespace ixion
