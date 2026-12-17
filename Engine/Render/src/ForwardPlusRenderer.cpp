#include <ixion/render/ForwardPlusRenderer.h>

#include <ixion/core/Log.h>
#include <ixion/engine/MeshComponent.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <locale>
#include <sstream>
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

RhiFormat ToRhiFormat(IxTexPixelFormat format) noexcept {
    switch (format) {
        case IxTexPixelFormat::RGBA8_SRGB:     return RhiFormat::RGBA8_SRGB;
        case IxTexPixelFormat::RGBA8_UNORM:    return RhiFormat::RGBA8_UNORM;
        case IxTexPixelFormat::BC7_SRGB:       return RhiFormat::BC7_SRGB;
        case IxTexPixelFormat::BC7_UNORM:      return RhiFormat::BC7_UNORM;
        case IxTexPixelFormat::ASTC_4x4_SRGB:  return RhiFormat::ASTC_4x4_SRGB;
        case IxTexPixelFormat::ASTC_4x4_UNORM: return RhiFormat::ASTC_4x4_UNORM;
        case IxTexPixelFormat::ASTC_6x6_SRGB:  return RhiFormat::ASTC_6x6_SRGB;
        case IxTexPixelFormat::ASTC_6x6_UNORM: return RhiFormat::ASTC_6x6_UNORM;
        case IxTexPixelFormat::ASTC_8x8_SRGB:  return RhiFormat::ASTC_8x8_SRGB;
        case IxTexPixelFormat::ASTC_8x8_UNORM: return RhiFormat::ASTC_8x8_UNORM;
        case IxTexPixelFormat::Unknown:        return RhiFormat::Unknown;
    }
    return RhiFormat::Unknown;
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
        m_materialRecords.clear();
        m_materialRecords.push_back(RegisteredMaterialRecord{
            defaultMat,
            BindlessMaterialRegistry::kDefaultWhiteSlot,
            BindlessMaterialRegistry::kDefaultFlatNormalSlot,
            BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot,
            BindlessMaterialRegistry::kDefaultWhiteSlot,
            BindlessMaterialRegistry::kDefaultWhiteSlot,
            ProceduralTextureKind::None
        });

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
        m_materialRecords.clear();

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

u32 ForwardPlusRenderer::RegisterBakedMesh(const BakedMeshView& meshView) noexcept {
    if (!m_initialized || m_device == nullptr || !meshView.IsValid()) {
        return 0U;
    }

    const usize vbBytes = meshView.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = meshView.indices.size() * sizeof(u32);

    const RhiBufferHandle vb = m_device->CreateBuffer(RhiBufferDesc{
        vbBytes,
        RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        "ForwardPlusBakedMeshVB"
    });
    const RhiBufferHandle ib = m_device->CreateBuffer(RhiBufferDesc{
        ibBytes,
        RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        "ForwardPlusBakedMeshIB"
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

    if (!m_device->UploadBufferData(vb, meshView.vertices.data(), vbBytes, 0U) ||
        !m_device->UploadBufferData(ib, meshView.indices.data(), ibBytes, 0U)) {
        m_device->DestroyBuffer(ib);
        m_device->DestroyBuffer(vb);
        return 0U;
    }

    try {
        m_meshes.push_back(GpuMeshEntry{
            vb,
            ib,
            static_cast<u32>(meshView.indices.size()),
            meshView.localBounds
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

u32 ForwardPlusRenderer::RegisterBakedTexture(const BakedTextureView& texView,
                                              const TierPolicy& policy,
                                              const char* debugName,
                                              u32* outAppliedMipSkip) noexcept {
    if (outAppliedMipSkip != nullptr) {
        *outAppliedMipSkip = 0U;
    }
    if (!m_initialized || m_device == nullptr || !texView.IsValid()) {
        return kInvalidBindlessSlot;
    }

    const RhiFormat rhiFormat = ToRhiFormat(texView.pixelFormat);
    if (rhiFormat == RhiFormat::Unknown) {
        return kInvalidBindlessSlot;
    }

    const GpuCapabilities gpuCaps = m_device->GetGpuCapabilities();
    if (IsBcCompressedFormat(rhiFormat) && !gpuCaps.supportsBcCompression) {
        IX_LOG_WARN("ForwardPlusRenderer",
                    "RegisterBakedTexture rejected '%s' (%s): GPU lacks BC compression support.",
                    debugName != nullptr ? debugName : "<baked>",
                    ToString(rhiFormat));
        return kInvalidBindlessSlot;
    }
    if (IsAstcCompressedFormat(rhiFormat) && !gpuCaps.supportsAstcLdr) {
        IX_LOG_WARN("ForwardPlusRenderer",
                    "RegisterBakedTexture rejected '%s' (%s): GPU lacks ASTC LDR support.",
                    debugName != nullptr ? debugName : "<baked>",
                    ToString(rhiFormat));
        return kInvalidBindlessSlot;
    }

    const u32 firstMip = ComputeMipSkipForTier(texView, policy);
    if (firstMip >= texView.mipCount) {
        return kInvalidBindlessSlot;
    }

    const u32 uploadMipCount = texView.mipCount - firstMip;
    const u32 baseWidth      = texView.mips[firstMip].width;
    const u32 baseHeight     = texView.mips[firstMip].height;
    if (baseWidth == 0U || baseHeight == 0U) {
        return kInvalidBindlessSlot;
    }

    RhiTextureDesc texDesc{};
    texDesc.width       = baseWidth;
    texDesc.height      = baseHeight;
    texDesc.mipLevels   = uploadMipCount;
    texDesc.format      = rhiFormat;
    texDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
    texDesc.debugName   = debugName != nullptr ? debugName : "ForwardPlusBakedTexture";
    texDesc.type        = RhiTextureType::Texture2D;
    texDesc.arrayLayers = 1U;

    const RhiTextureHandle texHandle = m_device->CreateTexture(texDesc);
    if (!texHandle.IsValid()) {
        return kInvalidBindlessSlot;
    }

    for (u32 m = 0U; m < uploadMipCount; ++m) {
        const BakedTextureMipView& mipView = texView.mips[firstMip + m];
        if (mipView.bytes.empty() ||
            !m_device->UploadTextureMipData(texHandle, m, 0U, mipView.bytes.data(), mipView.bytes.size())) {
            m_device->DestroyTexture(texHandle);
            return kInvalidBindlessSlot;
        }
    }

    const u32 slot = m_materials.RegisterTexture(texHandle, true);
    if (slot == kInvalidBindlessSlot) {
        m_device->DestroyTexture(texHandle);
        return kInvalidBindlessSlot;
    }

    if (outAppliedMipSkip != nullptr) {
        *outAppliedMipSkip = firstMip;
    }
    return slot;
}

GltfUploadResult ForwardPlusRenderer::UploadBakedPakScene(const PakArchive& pak,
                                                          const TierPolicy& policy,
                                                          u32* outTotalMipSkips) noexcept {
    GltfUploadResult result{};
    if (outTotalMipSkips != nullptr) {
        *outTotalMipSkips = 0U;
    }
    if (!m_initialized || m_device == nullptr || !pak.IsOpen()) {
        return result;
    }

    PakEntryView manifestEntry{};
    if (!pak.FindEntry("manifest.ixbake", manifestEntry) || manifestEntry.bytes.empty()) {
        IX_LOG_WARN("ForwardPlusRenderer", "UploadBakedPakScene: manifest.ixbake not found in .pak archive.");
        return result;
    }

    try {
        // Parse manifest.ixbake key=value table
        std::unordered_map<std::string, std::string> kv{};
        const std::string_view text(reinterpret_cast<const char*>(manifestEntry.bytes.data()),
                                    manifestEntry.bytes.size());
        usize pos = 0U;
        while (pos < text.size()) {
            const usize nl = text.find('\n', pos);
            std::string_view line = (nl == std::string_view::npos)
                                        ? text.substr(pos)
                                        : text.substr(pos, nl - pos);
            pos = (nl == std::string_view::npos) ? text.size() : (nl + 1U);

            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
                line.remove_suffix(1U);
            }
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
                line.remove_prefix(1U);
            }
            if (line.empty() || line.front() == '#') {
                continue;
            }
            const usize eq = line.find('=');
            if (eq != std::string_view::npos) {
                kv[std::string(line.substr(0U, eq))] = std::string(line.substr(eq + 1U));
            }
        }

        auto getStr = [&kv](const std::string& key) -> std::string {
            const auto it = kv.find(key);
            return (it != kv.end()) ? it->second : std::string{};
        };
        auto getU32 = [&getStr](const std::string& key, u32 fallback) -> u32 {
            const std::string s = getStr(key);
            if (s.empty()) return fallback;
            std::istringstream iss(s);
            iss.imbue(std::locale::classic());
            u32 v = fallback;
            iss >> v;
            return iss.fail() ? fallback : v;
        };
        auto getF32 = [&getStr](const std::string& key, f32 fallback) -> f32 {
            const std::string s = getStr(key);
            if (s.empty()) return fallback;
            std::istringstream iss(s);
            iss.imbue(std::locale::classic());
            f32 v = fallback;
            iss >> v;
            return (iss.fail() || !std::isfinite(v)) ? fallback : v;
        };
        auto parseCsvFloats = [](const std::string& s, f32* dst, usize count) {
            if (s.empty()) return;
            std::string replaced = s;
            for (char& ch : replaced) {
                if (ch == ',') ch = ' ';
            }
            std::istringstream iss(replaced);
            iss.imbue(std::locale::classic());
            for (usize i = 0U; i < count; ++i) {
                f32 v = dst[i];
                if (!(iss >> v) || !std::isfinite(v)) {
                    break;
                }
                dst[i] = v;
            }
        };

        const u32 meshCount     = getU32("mesh_count", 0U);
        const u32 materialCount = getU32("material_count", 0U);

        // 1. Upload baked meshes (1-based IDs matching glTF primitive order)
        for (u32 i = 0U; i < meshCount; ++i) {
            const std::string meshPath = getStr("mesh." + std::to_string(i) + ".path");
            if (meshPath.empty()) {
                continue;
            }
            BakedMeshView meshView{};
            if (!pak.ReadMeshView(meshPath, meshView)) {
                IX_LOG_WARN("ForwardPlusRenderer", "UploadBakedPakScene: failed to read mesh '%s'.", meshPath.c_str());
                return result;
            }
            if (RegisterBakedMesh(meshView) == 0U) {
                IX_LOG_WARN("ForwardPlusRenderer", "UploadBakedPakScene: failed to upload mesh '%s'.", meshPath.c_str());
                return result;
            }
            ++result.uploadedMeshes;
        }

        // 2. Upload & cache baked textures with tier mip-skip and safe fallback on unsupported formats
        std::unordered_map<std::string, u32> texSlotCache{};
        u32 totalMipSkips = 0U;

        auto resolveTexSlot = [&](const std::string& texPath, u32 defaultSlot) -> u32 {
            if (texPath.empty()) {
                return defaultSlot;
            }
            if (const auto it = texSlotCache.find(texPath); it != texSlotCache.end()) {
                return it->second;
            }
            BakedTextureView texView{};
            if (!pak.ReadTextureView(texPath, texView)) {
                IX_LOG_WARN("ForwardPlusRenderer", "UploadBakedPakScene: missing or invalid texture '%s'; using fallback.",
                            texPath.c_str());
                texSlotCache.emplace(texPath, defaultSlot);
                return defaultSlot;
            }

            u32 appliedSkip = 0U;
            const u32 slot  = RegisterBakedTexture(texView, policy, texPath.c_str(), &appliedSkip);
            if (slot == kInvalidBindlessSlot) {
                IX_LOG_WARN("ForwardPlusRenderer",
                            "UploadBakedPakScene: texture '%s' (%s) unsupported on active GPU; using fallback slot.",
                            texPath.c_str(),
                            ToString(texView.pixelFormat));
                texSlotCache.emplace(texPath, defaultSlot);
                return defaultSlot;
            }

            totalMipSkips += appliedSkip;
            ++result.uploadedTextures;
            texSlotCache.emplace(texPath, slot);
            return slot;
        };

        // 3. Register baked materials (1-based IDs matching glTF material order)
        for (u32 m = 0U; m < materialCount; ++m) {
            const std::string prefix = "mat." + std::to_string(m) + ".";
            MaterialData mat{};
            mat.name = getStr(prefix + "name");
            if (mat.name.empty()) {
                mat.name = "BakedMaterial_" + std::to_string(m);
            }

            f32 baseCol[4]{1.0f, 1.0f, 1.0f, 1.0f};
            parseCsvFloats(getStr(prefix + "base_color"), baseCol, 4U);
            mat.baseColorFactor = Vec4{baseCol[0], baseCol[1], baseCol[2], baseCol[3]};

            f32 emis[3]{0.0f, 0.0f, 0.0f};
            parseCsvFloats(getStr(prefix + "emissive"), emis, 3U);
            mat.emissiveFactor = Vec3{emis[0], emis[1], emis[2]};

            mat.metallicFactor    = getF32(prefix + "metallic", 0.0f);
            mat.roughnessFactor   = getF32(prefix + "roughness", 0.5f);
            mat.occlusionStrength = getF32(prefix + "occlusion_strength", 1.0f);
            mat.alphaMode         = static_cast<MaterialAlphaMode>(std::min(getU32(prefix + "alpha_mode", 0U), 2U));
            mat.alphaCutoff       = getF32(prefix + "alpha_cutoff", 0.5f);
            mat.doubleSided       = (getU32(prefix + "double_sided", 0U) != 0U);

            const std::string ormTex = getStr(prefix + "orm_tex");
            const std::string mrTex  = !ormTex.empty() ? ormTex : getStr(prefix + "mr_tex");
            const std::string occTex = !ormTex.empty() ? ormTex : getStr(prefix + "occlusion_tex");

            const u32 baseSlot = resolveTexSlot(getStr(prefix + "base_color_tex"), BindlessMaterialRegistry::kDefaultWhiteSlot);
            const u32 normSlot = resolveTexSlot(getStr(prefix + "normal_tex"), BindlessMaterialRegistry::kDefaultFlatNormalSlot);
            const u32 mrSlot   = resolveTexSlot(mrTex, BindlessMaterialRegistry::kDefaultMetallicRoughnessSlot);
            const u32 emisSlot = resolveTexSlot(getStr(prefix + "emissive_tex"), BindlessMaterialRegistry::kDefaultWhiteSlot);
            const u32 occSlot  = resolveTexSlot(occTex, BindlessMaterialRegistry::kDefaultWhiteSlot);

            if (RegisterMaterial(mat, baseSlot, normSlot, mrSlot, emisSlot, occSlot) > 0U) {
                ++result.uploadedMaterials;
            }
        }

        if (outTotalMipSkips != nullptr) {
            *outTotalMipSkips = totalMipSkips;
        }
        result.success = (meshCount == 0U) || (result.uploadedMeshes == meshCount);
        return result;
    } catch (...) {
        return result;
    }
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
        if (m_materialRecords.size() <= static_cast<usize>(bindlessMatId)) {
            m_materialRecords.resize(static_cast<usize>(bindlessMatId) + 1U);
        }
        MaterialData sanitized = material;
        sanitized.Sanitize();
        m_materialRecords[bindlessMatId] = RegisteredMaterialRecord{
            std::move(sanitized),
            baseColorSlot,
            normalSlot,
            mrSlot,
            emissiveSlot,
            occlusionSlot,
            ProceduralTextureKind::None
        };
        return bindlessMatId; // 1-based because slot 0 is pre-registered default material
    } catch (...) {
        return 0U;
    }
}

const MaterialData* ForwardPlusRenderer::GetMaterialData(u32 materialAssetId) const noexcept {
    if (materialAssetId == 0U || static_cast<usize>(materialAssetId) >= m_materialRecords.size()) {
        return nullptr;
    }
    return &m_materialRecords[materialAssetId].data;
}

bool ForwardPlusRenderer::UpdateMaterial(u32 materialAssetId, const MaterialData& material) noexcept {
    if (!m_initialized || m_device == nullptr ||
        materialAssetId == 0U || static_cast<usize>(materialAssetId) >= m_materialRecords.size()) {
        return false;
    }

    try {
        MaterialData sanitized = material;
        sanitized.Sanitize();

        RegisteredMaterialRecord& rec = m_materialRecords[materialAssetId];
        if (!m_materials.UpdateMaterial(materialAssetId,
                                        sanitized,
                                        rec.baseColorSlot,
                                        rec.normalSlot,
                                        rec.mrSlot,
                                        rec.emissiveSlot,
                                        rec.occlusionSlot)) {
            return false;
        }
        rec.data = std::move(sanitized);
        return true;
    } catch (...) {
        return false;
    }
}

bool ForwardPlusRenderer::SetMaterialProceduralTexture(u32 materialAssetId,
                                                       ProceduralTextureKind kind) noexcept {
    if (materialAssetId == 0U || static_cast<usize>(materialAssetId) >= m_materialRecords.size()) {
        return false;
    }
    m_materialRecords[materialAssetId].proceduralTexture = kind;
    return true;
}

ProceduralTextureKind ForwardPlusRenderer::GetMaterialProceduralTexture(u32 materialAssetId) const noexcept {
    if (materialAssetId == 0U || static_cast<usize>(materialAssetId) >= m_materialRecords.size()) {
        return ProceduralTextureKind::None;
    }
    return m_materialRecords[materialAssetId].proceduralTexture;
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
            (static_cast<usize>(matId) < m_materialRecords.size()) ? m_materialRecords[matId].data.doubleSided : false;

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
                                                    rgShadow,
                                                    config.wireframe)) {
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
