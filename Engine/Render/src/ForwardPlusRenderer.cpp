#include <ixion/render/ForwardPlusRenderer.h>

#include <ixion/core/Log.h>
#include <ixion/engine/MeshComponent.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_map>

namespace ixion {

namespace {

bool LoadSpirvBinary(const std::filesystem::path& filePath,
                     std::vector<u32>& outWords,
                     std::string* outError) noexcept {
    try {
        std::ifstream file(filePath, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            if (outError != nullptr) {
                *outError = "Failed to open SPIR-V file: " + filePath.string();
            }
            return false;
        }
        const std::streamsize byteSize = file.tellg();
        if (byteSize <= 0 || (byteSize % 4) != 0) {
            if (outError != nullptr) {
                *outError = "Invalid SPIR-V byte size in: " + filePath.string();
            }
            return false;
        }
        outWords.resize(static_cast<usize>(byteSize / 4));
        file.seekg(0, std::ios::beg);
        if (!file.read(reinterpret_cast<char*>(outWords.data()), byteSize)) {
            if (outError != nullptr) {
                *outError = "Failed to read SPIR-V contents from: " + filePath.string();
            }
            return false;
        }
        return true;
    } catch (...) {
        if (outError != nullptr) {
            *outError = "Unexpected exception loading SPIR-V file.";
        }
        return false;
    }
}

struct TextureCacheKey {
    i32  textureIndex = -1;
    bool isSrgb       = false;

    bool operator==(const TextureCacheKey&) const noexcept = default;
};

struct TextureCacheKeyHash {
    usize operator()(const TextureCacheKey& k) const noexcept {
        return (static_cast<usize>(static_cast<u32>(k.textureIndex)) << 1U) | (k.isSrgb ? 1ULL : 0ULL);
    }
};

} // namespace

bool LoadForwardPlusShadersFromDirectory(const std::filesystem::path& shaderDir,
                                         ForwardPlusShaderStorage& outStorage,
                                         std::string* outError) noexcept {
    outStorage = ForwardPlusShaderStorage{};
    if (outError != nullptr) {
        outError->clear();
    }

    if (shaderDir.empty()) {
        if (outError != nullptr) {
            *outError = "Shader directory path is empty.";
        }
        return false;
    }

    struct ShaderEntry {
        const char*       filename;
        std::vector<u32>* dst;
    };

    const std::array<ShaderEntry, 16> entries{{
        {"cluster_build.comp.spv",               &outStorage.clusterBuild},
        {"cluster_cull.comp.spv",                &outStorage.clusterCull},
        {"depth_prepass.vert.spv",               &outStorage.depthPrepassVert},
        {"forward_plus.vert.spv",                &outStorage.forwardPlusVert},
        {"forward_plus.frag.spv",                &outStorage.forwardPlusFrag},
        {"forward_plus_pbr_bindless.vert.spv",   &outStorage.forwardPlusBindlessVert},
        {"forward_plus_pbr_bindless.frag.spv",   &outStorage.forwardPlusBindlessFrag},
        {"ibl_brdf_lut.comp.spv",                &outStorage.iblBrdfLut},
        {"ibl_equirect_to_cube.comp.spv",        &outStorage.iblEquirectToCube},
        {"ibl_irradiance.comp.spv",              &outStorage.iblIrradiance},
        {"ibl_prefilter.comp.spv",               &outStorage.iblPrefilter},
        {"shadow_depth.vert.spv",                &outStorage.shadowDepthVert},
        {"bloom_downsample.comp.spv",            &outStorage.bloomDownsample},
        {"bloom_upsample.comp.spv",              &outStorage.bloomUpsample},
        {"tonemap_composite.vert.spv",           &outStorage.tonemapVert},
        {"tonemap_composite.frag.spv",           &outStorage.tonemapFrag}
    }};

    for (const ShaderEntry& entry : entries) {
        if (!LoadSpirvBinary(shaderDir / entry.filename, *entry.dst, outError)) {
            outStorage = ForwardPlusShaderStorage{};
            return false;
        }
    }

    return outStorage.IsValid();
}

ForwardPlusRenderer::~ForwardPlusRenderer() {
    Shutdown();
}

bool ForwardPlusRenderer::CreateHdrTargets() noexcept {
    DestroyHdrTargets();
    if (m_device == nullptr || m_width == 0U || m_height == 0U) {
        return false;
    }

    const RhiTextureDesc hdrDesc{
        m_width,
        m_height,
        1U,
        RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
        "ForwardPlusHdrColor"
    };

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_hdrColor[f] = m_device->CreateTexture(hdrDesc);
        if (!m_hdrColor[f].IsValid()) {
            DestroyHdrTargets();
            return false;
        }
    }
    return true;
}

void ForwardPlusRenderer::DestroyHdrTargets() noexcept {
    if (m_device != nullptr) {
        for (RhiTextureHandle& tex : m_hdrColor) {
            if (tex.IsValid()) {
                m_device->DestroyTexture(tex);
                tex = {};
            }
        }
    }
}

bool ForwardPlusRenderer::Initialize(IRhiDevice& device,
                                     const ForwardPlusRendererConfig& config,
                                     const ForwardPlusShaderBytecode& shaders) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    if (config.width == 0U || config.height == 0U ||
        config.outputFormat == RhiFormat::Unknown || !shaders.IsValid()) {
        IX_LOG_ERROR("ForwardPlusRenderer", "Initialize rejected invalid dimensions, outputFormat, or shaders.");
        return false;
    }

    m_device              = &device;
    m_width               = config.width;
    m_height              = config.height;
    m_outputFormat        = config.outputFormat;
    m_tierPolicy          = config.tierPolicy;
    m_iblDesc             = config.iblDesc;
    m_enableGpuTimestamps = config.enableGpuTimestamps;
    m_lastIblEnabled      = true;
    m_lastIblIntensity    = 1.0f;

    try {
        m_iblBrdfSpirv.assign(shaders.iblBrdfLut.begin(), shaders.iblBrdfLut.end());
        m_iblEquirectSpirv.assign(shaders.iblEquirectToCube.begin(), shaders.iblEquirectToCube.end());
        m_iblIrradianceSpirv.assign(shaders.iblIrradiance.begin(), shaders.iblIrradiance.end());
        m_iblPrefilterSpirv.assign(shaders.iblPrefilter.begin(), shaders.iblPrefilter.end());

        m_renderGraph = std::make_unique<RenderGraph>(device);
        m_renderGraph->EnableGpuTimestamps(m_enableGpuTimestamps);

        if (!m_clusterSystem.Initialize(device, m_tierPolicy, shaders.clusterBuild, shaders.clusterCull)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to initialize ClusteredLightSystem.");
            Shutdown();
            return false;
        }

        const u32 maxMats = std::max(config.maxMaterials, 1U);
        if (!m_materials.Initialize(device, maxMats)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to initialize BindlessMaterialRegistry.");
            Shutdown();
            return false;
        }

        // Pre-register material 0 as default material (matches MeshComponent::materialAssetId == 0)
        const MaterialData defaultMat{};
        const u32          defaultMatId = m_materials.RegisterMaterial(defaultMat);
        if (defaultMatId != 0U) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to register default material at slot 0.");
            Shutdown();
            return false;
        }
        m_materialDoubleSided.clear();
        m_materialDoubleSided.push_back(defaultMat.doubleSided);

        if (!m_shadowPass.Initialize(device, m_tierPolicy, shaders.shadowDepthVert)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to initialize ShadowMapPass.");
            Shutdown();
            return false;
        }

        if (!m_forwardPlusPass.Initialize(device,
                                          m_clusterSystem,
                                          shaders.depthPrepassVert,
                                          shaders.forwardPlusVert,
                                          shaders.forwardPlusFrag,
                                          RhiFormat::RGBA16_FLOAT,
                                          RhiFormat::D32_FLOAT)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to initialize ForwardPlusPass.");
            Shutdown();
            return false;
        }

        if (!m_forwardPlusPass.InitializeBindlessIbl(m_materials.GetLayout(),
                                                     shaders.forwardPlusBindlessVert,
                                                     shaders.forwardPlusBindlessFrag,
                                                     m_shadowPass.GetSetLayout())) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to initialize ForwardPlusPass Bindless+IBL+CSM.");
            Shutdown();
            return false;
        }

        const u32 bloomMips = m_tierPolicy.enableBloom ? config.bloomMipCount : 0U;
        const PostProcessShaderBytecode ppShaders{
            shaders.bloomDownsample,
            shaders.bloomUpsample,
            shaders.tonemapVert,
            shaders.tonemapFrag
        };
        if (!m_postProcess.Initialize(device, m_outputFormat, ppShaders, m_width, m_height, bloomMips)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to initialize PostProcessPass.");
            Shutdown();
            return false;
        }

        if (!CreateHdrTargets()) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to create per-frame HDR color targets.");
            Shutdown();
            return false;
        }

        // Build default procedural sky IBL
        const HdrImageData defaultSky = CreateProceduralSkyHdrImage(256U, 128U);
        const IblShaderBytecode iblShaders{
            m_iblBrdfSpirv,
            m_iblEquirectSpirv,
            m_iblIrradianceSpirv,
            m_iblPrefilterSpirv
        };
        if (!IblBuilder::BuildFromHdrImage(device, defaultSky, m_iblDesc, iblShaders, m_iblResources) ||
            !m_forwardPlusPass.BindIblResources(m_iblResources, m_lastIblIntensity, m_lastIblEnabled)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "Failed to build/bind initial procedural sky IBL.");
            Shutdown();
            return false;
        }

        m_localLightsScratch.reserve(256U);
        m_drawItemsScratch.reserve(512U);
        m_shadowItemsScratch.reserve(512U);
        m_frameCpuStats.fill(FrameCpuStats{});

        m_initialized = true;
        return true;
    } catch (...) {
        Shutdown();
        return false;
    }
}

void ForwardPlusRenderer::Shutdown() noexcept {
    if (m_device != nullptr) {
        m_device->WaitIdle();

        for (GpuMeshEntry& mesh : m_meshes) {
            if (mesh.indexBuffer.IsValid()) {
                m_device->DestroyBuffer(mesh.indexBuffer);
                mesh.indexBuffer = {};
            }
            if (mesh.vertexBuffer.IsValid()) {
                m_device->DestroyBuffer(mesh.vertexBuffer);
                mesh.vertexBuffer = {};
            }
        }
        m_meshes.clear();
        m_materialDoubleSided.clear();

        if (m_renderGraph) {
            m_renderGraph->Shutdown();
            m_renderGraph.reset();
        }

        DestroyHdrTargets();
        m_postProcess.Shutdown();
        m_forwardPlusPass.Shutdown();
        m_shadowPass.Shutdown();
        m_clusterSystem.Shutdown();
        m_materials.Shutdown();
        m_iblResources.Destroy(*m_device);
    }

    m_iblBrdfSpirv.clear();
    m_iblEquirectSpirv.clear();
    m_iblIrradianceSpirv.clear();
    m_iblPrefilterSpirv.clear();
    m_localLightsScratch.clear();
    m_drawItemsScratch.clear();
    m_shadowItemsScratch.clear();
    m_frameCpuStats.fill(FrameCpuStats{});

    m_device      = nullptr;
    m_initialized = false;
    m_width       = 0U;
    m_height      = 0U;
}

bool ForwardPlusRenderer::OnResize(u32 newWidth, u32 newHeight) noexcept {
    if (!m_initialized || m_device == nullptr || newWidth == 0U || newHeight == 0U) {
        return false;
    }
    if (newWidth == m_width && newHeight == m_height) {
        return true;
    }

    m_device->WaitIdle();

    m_width  = newWidth;
    m_height = newHeight;

    if (!CreateHdrTargets()) {
        IX_LOG_ERROR("ForwardPlusRenderer", "OnResize failed to recreate HDR targets (%ux%u).", newWidth, newHeight);
        return false;
    }

    if (m_renderGraph) {
        m_renderGraph->PurgeTransientPool();
    }

    if (!m_postProcess.Resize(newWidth, newHeight)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "OnResize failed to resize PostProcessPass (%ux%u).", newWidth, newHeight);
        return false;
    }

    return true;
}

u32 ForwardPlusRenderer::RegisterMesh(const MeshData& mesh) noexcept {
    if (!m_initialized || m_device == nullptr || !mesh.IsValid()) {
        return 0U;
    }

    const usize vbBytes = mesh.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = mesh.indices.size() * sizeof(u32);

    const char* name = mesh.name.empty() ? "ForwardPlusMesh" : mesh.name.c_str();
    const RhiBufferHandle vb = m_device->CreateBuffer(RhiBufferDesc{
        vbBytes,
        RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        name
    });
    const RhiBufferHandle ib = m_device->CreateBuffer(RhiBufferDesc{
        ibBytes,
        RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        name
    });
    if (!vb.IsValid() || !ib.IsValid()) {
        if (ib.IsValid()) {
            m_device->DestroyBuffer(ib);
        }
        if (vb.IsValid()) {
            m_device->DestroyBuffer(vb);
        }
        return 0U;
    }

    if (!m_device->UploadBufferData(vb, mesh.vertices.data(), vbBytes, 0U) ||
        !m_device->UploadBufferData(ib, mesh.indices.data(), ibBytes, 0U)) {
        m_device->DestroyBuffer(ib);
        m_device->DestroyBuffer(vb);
        return 0U;
    }

    try {
        m_meshes.push_back(GpuMeshEntry{
            vb,
            ib,
            static_cast<u32>(mesh.indices.size()),
            mesh.localBounds
        });
        return static_cast<u32>(m_meshes.size()); // 1-based ID
    } catch (...) {
        m_device->DestroyBuffer(ib);
        m_device->DestroyBuffer(vb);
        return 0U;
    }
}

u32 ForwardPlusRenderer::RegisterTexture(const ImageData& image,
                                         RhiFormat format,
                                         const char* debugName) noexcept {
    if (!m_initialized || m_device == nullptr || !image.IsValid()) {
        return kInvalidBindlessSlot;
    }
    return m_materials.CreateAndRegisterTexture(image, format, debugName);
}

u32 ForwardPlusRenderer::RegisterMaterial(const MaterialData& material,
                                          u32 baseColorSlot,
                                          u32 normalSlot,
                                          u32 mrSlot,
                                          u32 emissiveSlot,
                                          u32 occlusionSlot) noexcept {
    if (!m_initialized || m_device == nullptr) {
        return 0U;
    }

    const u32 bindlessMatId = m_materials.RegisterMaterial(
        material, baseColorSlot, normalSlot, mrSlot, emissiveSlot, occlusionSlot);
    if (bindlessMatId == kInvalidBindlessSlot) {
        return 0U;
    }

    try {
        if (m_materialDoubleSided.size() <= static_cast<usize>(bindlessMatId)) {
            m_materialDoubleSided.resize(static_cast<usize>(bindlessMatId) + 1U, false);
        }
        m_materialDoubleSided[bindlessMatId] = material.doubleSided;
        return bindlessMatId; // 1-based because slot 0 is pre-registered default material
    } catch (...) {
        return 0U;
    }
}

GltfUploadResult ForwardPlusRenderer::UploadGltfSceneAssets(const GltfSceneData& gltfScene) noexcept {
    GltfUploadResult res{};
    if (!m_initialized || m_device == nullptr || !gltfScene.IsValid()) {
        return res;
    }

    try {
        // 1. Upload every primitive (1-based meshAssetId = primIdx + 1 on fresh renderer)
        for (const GltfPrimitiveAsset& prim : gltfScene.primitives) {
            const u32 meshId = RegisterMesh(prim.mesh);
            if (meshId == 0U) {
                IX_LOG_ERROR("ForwardPlusRenderer", "UploadGltfSceneAssets failed uploading primitive '%s'.",
                             prim.mesh.name.c_str());
                return res;
            }
            ++res.uploadedMeshes;
        }

        // 2. Cached texture upload keyed by (textureIndex, isSrgb)
        std::unordered_map<TextureCacheKey, u32, TextureCacheKeyHash> texCache;
        texCache.reserve(gltfScene.textures.size() * 2U);

        auto resolveTextureSlot = [&](i32 textureIndex, bool isSrgb, u32 fallbackSlot) -> u32 {
            if (textureIndex < 0 || static_cast<usize>(textureIndex) >= gltfScene.textures.size()) {
                return fallbackSlot;
            }
            const TextureCacheKey key{textureIndex, isSrgb};
            if (const auto it = texCache.find(key); it != texCache.end()) {
                return it->second;
            }

            const GltfTextureAsset& texAsset = gltfScene.textures[static_cast<usize>(textureIndex)];
            const RhiFormat         format   = isSrgb ? RhiFormat::RGBA8_SRGB : RhiFormat::RGBA8_UNORM;
            const char*             dbgName  = texAsset.name.empty() ? "GltfTexture" : texAsset.name.c_str();

            u32 slot = fallbackSlot;
            if (texAsset.isEmbedded && texAsset.embeddedImage.IsValid()) {
                const u32 uploaded = RegisterTexture(texAsset.embeddedImage, format, dbgName);
                if (uploaded != kInvalidBindlessSlot) {
                    slot = uploaded;
                    ++res.uploadedTextures;
                } else {
                    IX_LOG_WARN("ForwardPlusRenderer", "Failed GPU upload for embedded texture '%s'; using fallback.",
                                dbgName);
                }
            } else if (!texAsset.uriPath.empty()) {
                ImageData   loaded{};
                std::string err{};
                if (LoadImageFromFile(texAsset.uriPath, loaded, &err)) {
                    const u32 uploaded = RegisterTexture(loaded, format, dbgName);
                    if (uploaded != kInvalidBindlessSlot) {
                        slot = uploaded;
                        ++res.uploadedTextures;
                    } else {
                        IX_LOG_WARN("ForwardPlusRenderer", "Failed GPU upload for texture '%s'; using fallback.",
                                    texAsset.uriPath.c_str());
                    }
                } else {
                    IX_LOG_WARN("ForwardPlusRenderer", "Missing or unreadable texture '%s' (%s); using fallback.",
                                texAsset.uriPath.c_str(), err.c_str());
                }
            }

            texCache.emplace(key, slot);
            return slot;
        };

        // 3. Upload every material
        for (const GltfMaterialAsset& matAsset : gltfScene.materials) {
            const u32 baseSlot = resolveTextureSlot(
                matAsset.baseColorTextureIndex, true, BindlessMaterialRegistry::kDefaultWhiteSlot);
            const u32 normSlot = resolveTextureSlot(
                matAsset.normalTextureIndex, false, BindlessMaterialRegistry::kDefaultFlatNormalSlot);
            const u32 mrSlot = resolveTextureSlot(
                matAsset.metallicRoughnessTextureIndex, false, BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot);
            const u32 emisSlot = resolveTextureSlot(
                matAsset.emissiveTextureIndex, true, BindlessMaterialRegistry::kDefaultWhiteSlot);
            const u32 occSlot = resolveTextureSlot(
                matAsset.occlusionTextureIndex, false, BindlessMaterialRegistry::kDefaultWhiteSlot);

            const u32 matId = RegisterMaterial(
                matAsset.material, baseSlot, normSlot, mrSlot, emisSlot, occSlot);
            if (matId == 0U) {
                IX_LOG_ERROR("ForwardPlusRenderer", "UploadGltfSceneAssets failed registering material '%s'.",
                             matAsset.material.name.c_str());
                return res;
            }
            ++res.uploadedMaterials;
        }

        res.success = true;
        return res;
    } catch (...) {
        return res;
    }
}

bool ForwardPlusRenderer::SetEnvironmentHdr(const HdrImageData& hdrImage) noexcept {
    if (!m_initialized || m_device == nullptr || !hdrImage.IsValid()) {
        return false;
    }

    const IblShaderBytecode iblShaders{
        m_iblBrdfSpirv,
        m_iblEquirectSpirv,
        m_iblIrradianceSpirv,
        m_iblPrefilterSpirv
    };

    IblResources newIbl{};
    if (!IblBuilder::BuildFromHdrImage(*m_device, hdrImage, m_iblDesc, iblShaders, newIbl)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "SetEnvironmentHdr failed to precompute IBL.");
        return false;
    }

    // Wait idle before mutating Set 2 descriptor set and destroying previous IBL textures
    m_device->WaitIdle();
    if (!m_forwardPlusPass.BindIblResources(newIbl, m_lastIblIntensity, m_lastIblEnabled)) {
        newIbl.Destroy(*m_device);
        IX_LOG_ERROR("ForwardPlusRenderer", "SetEnvironmentHdr failed to bind new IBL resources.");
        return false;
    }

    m_iblResources.Destroy(*m_device);
    m_iblResources = newIbl;
    return true;
}

bool ForwardPlusRenderer::RenderToSwapchain(IRhiCommandList& cmd,
                                            IRhiSwapchain& swapchain,
                                            u32 swapchainImageIndex,
                                            const Scene& scene,
                                            const Camera& camera,
                                            const ForwardPlusFrameConfig& config) noexcept {
    if (!m_initialized || swapchain.GetWidth() != m_width || swapchain.GetHeight() != m_height) {
        IX_LOG_ERROR("ForwardPlusRenderer", "RenderToSwapchain rejected uninitialized renderer or size mismatch.");
        return false;
    }

    TargetBinding target{};
    target.isSwapchain         = true;
    target.swapchain           = &swapchain;
    target.swapchainImageIndex = swapchainImageIndex;

    return RenderFrameInternal(cmd, swapchain.GetCurrentFrameIndex(), target, scene, camera, config);
}

bool ForwardPlusRenderer::RenderToTexture(IRhiCommandList& cmd,
                                          u32 frameIndex,
                                          RhiTextureHandle targetColor,
                                          const RhiTextureDesc& targetDesc,
                                          RhiTextureLayout initialLayout,
                                          RhiTextureLayout finalLayout,
                                          const Scene& scene,
                                          const Camera& camera,
                                          const ForwardPlusFrameConfig& config) noexcept {
    if (!m_initialized || !targetColor.IsValid() ||
        targetDesc.width != m_width || targetDesc.height != m_height) {
        IX_LOG_ERROR("ForwardPlusRenderer", "RenderToTexture rejected invalid target or size mismatch.");
        return false;
    }

    TargetBinding target{};
    target.isSwapchain   = false;
    target.texture       = targetColor;
    target.textureDesc   = targetDesc;
    target.initialLayout = initialLayout;
    target.finalLayout   = finalLayout;

    return RenderFrameInternal(cmd, frameIndex, target, scene, camera, config);
}

bool ForwardPlusRenderer::RenderFrameInternal(IRhiCommandList& cmd,
                                              u32 frameIndex,
                                              const TargetBinding& target,
                                              const Scene& scene,
                                              const Camera& camera,
                                              const ForwardPlusFrameConfig& config) noexcept {
    if (!m_initialized || m_device == nullptr || !m_renderGraph) {
        return false;
    }

    const u32 slot = frameIndex % kRgMaxFramesInFlight;

    // 1. Update live IBL toggle/intensity only when changed (WaitIdle guarantees zero in-flight Set 2 mutation)
    const f32 safeIblIntensity = (std::isfinite(config.iblIntensity) && config.iblIntensity >= 0.0f)
                                     ? config.iblIntensity
                                     : 1.0f;
    if (config.enableIbl != m_lastIblEnabled ||
        std::fabs(safeIblIntensity - m_lastIblIntensity) > 1e-4f) {
        m_device->WaitIdle();
        if (!m_forwardPlusPass.BindIblResources(m_iblResources, safeIblIntensity, config.enableIbl)) {
            return false;
        }
        m_lastIblEnabled   = config.enableIbl;
        m_lastIblIntensity = safeIblIntensity;
    }

    // 2. Collect ECS lights (directional + local point/spot)
    GpuLightData primaryDir{};
    primaryDir.type = 0xFFFFFFFFU;
    const u32 activeLocalLights = CollectSceneLights(
        scene, m_localLightsScratch, &primaryDir, kMaxActiveLocalLights);

    Vec3 sunDir       = config.fallbackSunDirection;
    Vec3 sunColor     = config.fallbackSunColor;
    f32  sunIntensity = config.fallbackSunIntensity;
    bool sunCastsShadows = config.shadows.enabled;

    if (primaryDir.type == static_cast<u32>(LightType::Directional)) {
        // LightComponent stores emission direction (light -> scene); shading/CSM expect vector toward light
        sunDir = -Vec3{
            primaryDir.directionAndOuterCos.x,
            primaryDir.directionAndOuterCos.y,
            primaryDir.directionAndOuterCos.z
        };
        sunColor     = Vec3{primaryDir.colorAndIntensity.x, primaryDir.colorAndIntensity.y, primaryDir.colorAndIntensity.z};
        sunIntensity = primaryDir.colorAndIntensity.w;
        sunCastsShadows = config.shadows.enabled &&
                          ((primaryDir.flags & static_cast<u32>(LightFlags::CastShadows)) != 0U);
    }

    const SceneUniformData sceneUbo = BuildSceneUniform(
        camera, sunDir, sunColor, sunIntensity, config.ambientStrength, config.timeSeconds);

    // 3. Collect renderable meshes: CPU Frustum Culling for camera, full set for CSM shadow casters
    m_drawItemsScratch.clear();
    m_shadowItemsScratch.clear();

    const Frustum frustum = camera.ComputeFrustum();
    const u32     matCount = m_materials.GetRegisteredMaterialCount();
    u32           culledMeshes = 0U;

    const auto meshView = scene.GetRegistry().view<const TransformComponent, const MeshComponent>();
    for (const Entity entity : meshView) {
        const auto& tfComp   = meshView.get<const TransformComponent>(entity);
        const auto& meshComp = meshView.get<const MeshComponent>(entity);
        if (!meshComp.visible || meshComp.meshAssetId == 0U ||
            static_cast<usize>(meshComp.meshAssetId) > m_meshes.size()) {
            continue;
        }

        const GpuMeshEntry& gpuMesh = m_meshes[static_cast<usize>(meshComp.meshAssetId - 1U)];
        const u32 matId = (meshComp.materialAssetId < matCount) ? meshComp.materialAssetId : 0U;
        const bool isDoubleSided =
            (static_cast<usize>(matId) < m_materialDoubleSided.size()) ? m_materialDoubleSided[matId] : false;

        // Shadow casters are not frustum-culled by the camera so off-screen geometry still casts shadows inward
        if (sunCastsShadows && m_shadowPass.IsActive()) {
            ShadowDrawItem shadowItem{};
            shadowItem.vertexBuffer  = gpuMesh.vertexBuffer;
            shadowItem.indexBuffer   = gpuMesh.indexBuffer;
            shadowItem.indexCount    = gpuMesh.indexCount;
            shadowItem.useU16Indices = false;
            shadowItem.model         = tfComp.worldMatrix;
            shadowItem.doubleSided   = isDoubleSided;
            m_shadowItemsScratch.push_back(shadowItem);
        }

        if (config.enableFrustumCulling) {
            const AABB& boundsSrc = meshComp.localBounds.IsValid() ? meshComp.localBounds : gpuMesh.localBounds;
            if (boundsSrc.IsValid()) {
                const AABB worldBounds = boundsSrc.TransformBy(tfComp.worldMatrix);
                if (!frustum.IntersectsAABB(worldBounds)) {
                    ++culledMeshes;
                    continue;
                }
            }
        }

        ForwardPlusBindlessDrawItem drawItem{};
        drawItem.pushConstants = BuildObjectPushConstants(tfComp.worldMatrix);
        drawItem.vertexBuffer  = gpuMesh.vertexBuffer;
        drawItem.indexBuffer   = gpuMesh.indexBuffer;
        drawItem.indexCount    = gpuMesh.indexCount;
        drawItem.materialId    = matId;
        drawItem.useU16Indices = false;
        drawItem.doubleSided   = isDoubleSided;
        m_drawItemsScratch.push_back(drawItem);
    }

    // 4. Pre-bind PostProcess descriptors OUTSIDE any RenderPass (0 updates in steady state)
    PostProcessSettings effectivePost = config.postProcess;
    if (!m_tierPolicy.enableBloom) {
        effectivePost.bloomEnabled = false;
    }
    if (!m_postProcess.PrepareFrameDescriptors(slot, m_hdrColor[slot], effectivePost.bloomEnabled)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "Failed to prepare PostProcessPass descriptors.");
        return false;
    }

    // 5. Build, compile, and execute RenderGraph
    m_renderGraph->Reset();

    ShadowSettings effectiveShadows = config.shadows;
    effectiveShadows.enabled        = sunCastsShadows;

    RgTextureHandle rgShadow{};
    if (!m_shadowPass.AddToRenderGraph(*m_renderGraph,
                                       slot,
                                       camera,
                                       sunDir,
                                       effectiveShadows,
                                       m_shadowItemsScratch,
                                       rgShadow)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "ShadowMapPass::AddToRenderGraph failed.");
        return false;
    }

    ClusteredPassHandles clusterHandles{};
    if (!m_clusterSystem.AddToRenderGraph(*m_renderGraph,
                                          slot,
                                          camera,
                                          m_width,
                                          m_height,
                                          m_localLightsScratch,
                                          config.debugMode,
                                          clusterHandles)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "ClusteredLightSystem::AddToRenderGraph failed.");
        return false;
    }

    const RhiTextureDesc hdrDesc{
        m_width,
        m_height,
        1U,
        RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
        "ForwardPlusHdrColor"
    };
    const RgTextureHandle rgHdr = m_renderGraph->ImportTexture(
        "ForwardPlusHdrColor",
        m_hdrColor[slot],
        hdrDesc,
        RhiTextureLayout::Undefined,
        RhiTextureLayout::ShaderReadOnly);

    const RgTextureHandle rgDepth = m_renderGraph->CreateTexture(
        "SceneDepth",
        RhiTextureDesc{m_width, m_height, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::None, "SceneDepth"});

    RgTextureHandle rgOutput{};
    if (target.isSwapchain) {
        rgOutput = m_renderGraph->ImportSwapchain("SwapchainTarget", target.swapchain, target.swapchainImageIndex);
    } else {
        rgOutput = m_renderGraph->ImportTexture(
            "OffscreenTarget", target.texture, target.textureDesc, target.initialLayout, target.finalLayout);
    }
    if (!rgHdr.IsValid() || !rgDepth.IsValid() || !rgOutput.IsValid()) {
        IX_LOG_ERROR("ForwardPlusRenderer", "Failed to register HDR/Depth/Output RenderGraph handles.");
        return false;
    }

    if (!m_forwardPlusPass.AddBindlessToRenderGraph(*m_renderGraph,
                                                    slot,
                                                    sceneUbo,
                                                    clusterHandles,
                                                    m_materials,
                                                    rgHdr,
                                                    rgDepth,
                                                    m_drawItemsScratch,
                                                    config.enableDepthPrepass,
                                                    config.clearColor,
                                                    &m_shadowPass,
                                                    rgShadow)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "ForwardPlusPass::AddBindlessToRenderGraph failed.");
        return false;
    }

    if (!m_postProcess.AddToRenderGraph(*m_renderGraph, slot, rgHdr, rgOutput, effectivePost)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "PostProcessPass::AddToRenderGraph failed.");
        return false;
    }

    if (!m_renderGraph->Compile()) {
        IX_LOG_ERROR("ForwardPlusRenderer", "RenderGraph::Compile failed.");
        return false;
    }

    if (!m_renderGraph->Execute(cmd, slot)) {
        IX_LOG_ERROR("ForwardPlusRenderer", "RenderGraph::Execute failed.");
        return false;
    }

    const RgCompiledStats& rgStats = m_renderGraph->GetCompiledStats();
    FrameCpuStats&         cpu     = m_frameCpuStats[slot];
    cpu.submittedMeshes            = static_cast<u32>(m_drawItemsScratch.size());
    cpu.culledMeshes               = culledMeshes;
    cpu.shadowCasters              = static_cast<u32>(m_shadowItemsScratch.size());
    cpu.activeLocalLights          = activeLocalLights;
    cpu.executedGraphPasses        = rgStats.executedPasses;
    cpu.culledGraphPasses          = rgStats.culledPasses;

    return true;
}

bool ForwardPlusRenderer::CollectFrameMetrics(u32 completedFrameIndex,
                                              ForwardPlusFrameMetrics& outMetrics) noexcept {
    outMetrics = ForwardPlusFrameMetrics{};
    if (!m_initialized || !m_renderGraph) {
        return false;
    }

    const u32            slot = completedFrameIndex % kRgMaxFramesInFlight;
    const FrameCpuStats& cpu  = m_frameCpuStats[slot];

    outMetrics.submittedMeshes     = cpu.submittedMeshes;
    outMetrics.culledMeshes        = cpu.culledMeshes;
    outMetrics.shadowCasters       = cpu.shadowCasters;
    outMetrics.activeLocalLights   = cpu.activeLocalLights;
    outMetrics.executedGraphPasses = cpu.executedGraphPasses;
    outMetrics.culledGraphPasses   = cpu.culledGraphPasses;
    outMetrics.totalGpuTimeMs      = 0.0;

    if (m_renderGraph->CollectGpuTimings(slot, outMetrics.passTimings)) {
        for (const RgPassTiming& t : outMetrics.passTimings) {
            if (t.valid && t.gpuTimeMs >= 0.0) {
                outMetrics.totalGpuTimeMs += t.gpuTimeMs;
            }
        }
    }

    return true;
}

} // namespace ixion
