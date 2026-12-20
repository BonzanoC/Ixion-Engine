#include <ixion/render/ForwardPlusRenderer.h>

#include <ixion/core/Log.h>
#include <ixion/engine/MeshComponent.h>
#include <ixion/engine/MeshOptimizer.h>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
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

Vec4 ComputeBoundingSphereFromAabb(const AABB& bounds) noexcept {
    if (!bounds.IsValid()) {
        return Vec4{0.0f, 0.0f, 0.0f, 0.0f};
    }
    const Vec3 center  = bounds.Center();
    const Vec3 extents = bounds.Extents();
    const f32  radius  = std::sqrt(extents.x * extents.x + extents.y * extents.y + extents.z * extents.z);
    return Vec4{center.x, center.y, center.z, radius};
}

bool FrustumIntersectsSphere(const Frustum& frustum, const Vec3& center, f32 radius) noexcept {
    for (const FrustumPlane& plane : frustum.planes) {
        if (plane.SignedDistance(center) < -radius) {
            return false;
        }
    }
    return true;
}

void DestroyBufferIfValid(IRhiDevice& device, RhiBufferHandle& handle) noexcept {
    if (handle.IsValid()) {
        device.DestroyBuffer(handle);
        handle = {};
    }
}

GpuCullStats MergeGpuCullPhase2Stats(const GpuCullStats& p1, const GpuCullStats& p2) noexcept {
    GpuCullStats merged               = p1;
    merged.singleSidedDrawCount      += p2.singleSidedDrawCount;
    merged.doubleSidedDrawCount      += p2.doubleSidedDrawCount;
    merged.visibleMeshletCount       += p2.visibleMeshletCount;
    merged.overflowedDrawCount       += p2.overflowedDrawCount;
    merged.hiZCulledMeshletCount      = p2.hiZCulledMeshletCount;
    merged.hiZDisoccludedMeshletCount = p2.hiZDisoccludedMeshletCount;
    merged.phase2DrawCount            = p2.phase2DrawCount;
    return merged;
}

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

    // Optional VK_EXT_mesh_shader SPIR-V modules (missing files do not fail primary path loading)
    std::error_code ec{};
    const std::filesystem::path taskPath      = shaderDir / "meshlet_opportunistic.task.spv";
    const std::filesystem::path meshPath      = shaderDir / "meshlet_opportunistic.mesh.spv";
    const std::filesystem::path depthMeshPath = shaderDir / "meshlet_depth.mesh.spv";
    if (std::filesystem::is_regular_file(taskPath, ec) &&
        std::filesystem::is_regular_file(meshPath, ec) &&
        std::filesystem::is_regular_file(depthMeshPath, ec)) {
        std::vector<u32> taskWords{};
        std::vector<u32> meshWords{};
        std::vector<u32> depthMeshWords{};
        if (LoadSpirvBinary(taskPath, taskWords, nullptr) &&
            LoadSpirvBinary(meshPath, meshWords, nullptr) &&
            LoadSpirvBinary(depthMeshPath, depthMeshWords, nullptr)) {
            outStorage.meshletTask      = std::move(taskWords);
            outStorage.meshletMesh      = std::move(meshWords);
            outStorage.meshletDepthMesh = std::move(depthMeshWords);
        }
    }

    // Optional GPU-driven culling & vertex shaders (missing files do not fail primary path loading)
    const std::filesystem::path cullCompPath      = shaderDir / "gpu_cull_meshlets.comp.spv";
    const std::filesystem::path gpuDrivenVertPath = shaderDir / "forward_plus_gpu_driven.vert.spv";
    const std::filesystem::path gpuDepthVertPath  = shaderDir / "depth_prepass_gpu_driven.vert.spv";
    if (std::filesystem::is_regular_file(cullCompPath, ec) &&
        std::filesystem::is_regular_file(gpuDrivenVertPath, ec) &&
        std::filesystem::is_regular_file(gpuDepthVertPath, ec)) {
        std::vector<u32> cullWords{};
        std::vector<u32> gpuVertWords{};
        std::vector<u32> gpuDepthWords{};
        if (LoadSpirvBinary(cullCompPath, cullWords, nullptr) &&
            LoadSpirvBinary(gpuDrivenVertPath, gpuVertWords, nullptr) &&
            LoadSpirvBinary(gpuDepthVertPath, gpuDepthWords, nullptr)) {
            outStorage.gpuCullMeshletsComp      = std::move(cullWords);
            outStorage.forwardPlusGpuDrivenVert = std::move(gpuVertWords);
            outStorage.depthPrepassGpuDrivenVert = std::move(gpuDepthWords);
        }
    }

    // Optional Hi-Z pyramid downsample compute shader (missing file does not fail loading)
    const std::filesystem::path hiZDownsamplePath = shaderDir / "hiz_downsample.comp.spv";
    if (std::filesystem::is_regular_file(hiZDownsamplePath, ec)) {
        std::vector<u32> hiZWords{};
        if (LoadSpirvBinary(hiZDownsamplePath, hiZWords, nullptr)) {
            outStorage.hiZDownsampleComp = std::move(hiZWords);
        }
    }

    // Optional indirect VK_EXT_mesh_shader SPIR-V modules (missing files do not fail loading)
    const std::filesystem::path indTaskPath      = shaderDir / "meshlet_indirect.task.spv";
    const std::filesystem::path indMeshPath      = shaderDir / "meshlet_indirect.mesh.spv";
    const std::filesystem::path indDepthMeshPath = shaderDir / "meshlet_indirect_depth.mesh.spv";
    if (std::filesystem::is_regular_file(indTaskPath, ec) &&
        std::filesystem::is_regular_file(indMeshPath, ec) &&
        std::filesystem::is_regular_file(indDepthMeshPath, ec)) {
        std::vector<u32> indTaskWords{};
        std::vector<u32> indMeshWords{};
        std::vector<u32> indDepthMeshWords{};
        if (LoadSpirvBinary(indTaskPath, indTaskWords, nullptr) &&
            LoadSpirvBinary(indMeshPath, indMeshWords, nullptr) &&
            LoadSpirvBinary(indDepthMeshPath, indDepthMeshWords, nullptr)) {
            outStorage.meshletIndirectTask      = std::move(indTaskWords);
            outStorage.meshletIndirectMesh      = std::move(indMeshWords);
            outStorage.meshletIndirectDepthMesh = std::move(indDepthMeshWords);
        }
    }

    return outStorage.IsValid();
}

const char* ToString(GeometryPipelinePath path) noexcept {
    switch (path) {
        case GeometryPipelinePath::Auto:                            return "Auto";
        case GeometryPipelinePath::PrimaryVertex:                   return "PrimaryVertex";
        case GeometryPipelinePath::OpportunisticMeshShader:         return "MeshShader";
        case GeometryPipelinePath::PrimaryVertexGpuDriven:          return "PrimaryVertexGpuDriven";
        case GeometryPipelinePath::OpportunisticMeshShaderIndirect: return "MeshShaderIndirect";
    }
    return "Unknown";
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

void ForwardPlusRenderer::DestroyMeshShaderBuffers() noexcept {
    if (m_device != nullptr) {
        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            DestroyBufferIfValid(*m_device, m_meshFrameObjectBuffers[f]);
            m_meshFrameObjectCapacities[f]      = 0U;
            m_meshGeometryBindingNeedsUpdate[f] = true;
        }
        DestroyBufferIfValid(*m_device, m_globalMeshInfoBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletFirstIndexBuffer);
        DestroyBufferIfValid(*m_device, m_globalIndexBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletTriangleBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletVertexBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletBuffer);
        DestroyBufferIfValid(*m_device, m_globalVertexBuffer);
    }
    m_globalVertexBufferBytes          = 0U;
    m_globalIndexBufferBytes           = 0U;
    m_globalMeshletBufferBytes         = 0U;
    m_globalMeshletFirstIndexBytes     = 0U;
    m_globalMeshInfoBufferBytes        = 0U;
    m_globalMeshletVertexBufferBytes   = 0U;
    m_globalMeshletTriangleBufferBytes = 0U;
    m_globalGeometryDirty              = !m_globalVertices.empty();
    m_indirectMeshGeometryBound        = false;
}

bool ForwardPlusRenderer::SupportsMeshShaderPath() const noexcept {
    return m_initialized &&
           m_device != nullptr &&
           m_device->GetGpuCapabilities().supportsMeshShaders &&
           m_tierPolicy.allowMeshShaders &&
           m_forwardPlusPass.SupportsMeshShaders();
}

bool ForwardPlusRenderer::SupportsIndirectMeshShaderPath() const noexcept {
    return SupportsMeshShaderPath() &&
           SupportsGpuDrivenPath() &&
           m_forwardPlusPass.SupportsIndirectMeshShaders();
}

bool ForwardPlusRenderer::SupportsGpuDrivenPath() const noexcept {
    return m_initialized &&
           m_device != nullptr &&
           m_gpuCulling.IsInitialized() &&
           m_forwardPlusPass.SupportsGpuDriven();
}

bool ForwardPlusRenderer::SupportsHiZCulling() const noexcept {
    return SupportsGpuDrivenPath() && m_hiZPass.IsInitialized();
}

void ForwardPlusRenderer::InvalidateHiZHistory() noexcept {
    if (m_hiZPass.IsInitialized()) {
        m_hiZPass.InvalidateHistory();
    }
    m_hasPrevCullMatrix = false;
    m_hasBuiltHiZSlot   = false;
    m_lastBuiltHiZSlot  = 0U;
}

bool ForwardPlusRenderer::ReadbackLatestGpuCullStats(GpuCullStats& outStats) const noexcept {
    outStats = GpuCullStats{};
    if (!SupportsGpuDrivenPath() || !m_hasGpuDrivenFrameSubmitted) {
        return false;
    }
    GpuCullStats p1{};
    if (!m_gpuCulling.ReadbackStats(m_lastGpuDrivenSlot, p1)) {
        return false;
    }
    if (m_gpuDrivenPhase2Submitted[m_lastGpuDrivenSlot]) {
        GpuCullStats p2{};
        if (m_gpuCulling.ReadbackPhase2Stats(m_lastGpuDrivenSlot, p2)) {
            outStats = MergeGpuCullPhase2Stats(p1, p2);
            return true;
        }
    }
    outStats = p1;
    return true;
}

void ForwardPlusRenderer::AppendMeshletsToGlobalPool(std::span<const Vertex3D> vertices,
                                                     std::span<const MeshletDescriptor> meshlets,
                                                     std::span<const u32> meshletVertices,
                                                     std::span<const u8> meshletTriangles,
                                                     u32& outVertexBase,
                                                     u32& outMeshletBase,
                                                     u32& outMeshletVertexBase,
                                                     u32& outMeshletTriangleBaseByte) {
    outVertexBase              = static_cast<u32>(m_globalVertices.size());
    outMeshletBase             = static_cast<u32>(m_globalMeshlets.size());
    outMeshletVertexBase       = static_cast<u32>(m_globalMeshletVertices.size());
    outMeshletTriangleBaseByte = static_cast<u32>(m_globalMeshletTrianglesU32.size() * sizeof(u32));

    m_globalVertices.insert(m_globalVertices.end(), vertices.begin(), vertices.end());
    m_globalMeshlets.insert(m_globalMeshlets.end(), meshlets.begin(), meshlets.end());
    m_globalMeshletVertices.insert(m_globalMeshletVertices.end(), meshletVertices.begin(), meshletVertices.end());

    m_globalMeshletFirstIndices.reserve(m_globalMeshletFirstIndices.size() + meshlets.size());
    for (const MeshletDescriptor& desc : meshlets) {
        m_globalMeshletFirstIndices.push_back(static_cast<u32>(m_globalIndices.size()));
        for (u32 t = 0U; t < desc.triangleCount; ++t) {
            const usize triBase = static_cast<usize>(desc.triangleOffset) + static_cast<usize>(t) * 3U;
            const u32   i0      = meshletVertices[desc.vertexOffset + meshletTriangles[triBase + 0U]];
            const u32   i1      = meshletVertices[desc.vertexOffset + meshletTriangles[triBase + 1U]];
            const u32   i2      = meshletVertices[desc.vertexOffset + meshletTriangles[triBase + 2U]];
            m_globalIndices.push_back(i0);
            m_globalIndices.push_back(i1);
            m_globalIndices.push_back(i2);
        }
    }

    const usize wordCount = (meshletTriangles.size() + 3U) / 4U;
    if (wordCount > 0U) {
        const usize prevWords = m_globalMeshletTrianglesU32.size();
        m_globalMeshletTrianglesU32.resize(prevWords + wordCount, 0U);
        std::memcpy(m_globalMeshletTrianglesU32.data() + prevWords,
                    meshletTriangles.data(),
                    meshletTriangles.size());
    }
    m_globalGeometryDirty = true;
}

void ForwardPlusRenderer::AppendRawFallbackToGlobalPool(std::span<const Vertex3D> vertices,
                                                        std::span<const u32> indices,
                                                        const Vec4& boundingSphere,
                                                        u32& outVertexBase,
                                                        u32& outMeshletBase,
                                                        u32& outMeshletCount,
                                                        u32& outMeshletVertexBase,
                                                        u32& outMeshletTriangleBaseByte) {
    // Partition raw triangle list into <= 21-triangle chunks (<= 63 unique verts <= 64, <= 21 tris <= 124)
    constexpr u32 kMaxChunkTris = 21U;
    const u32 totalTris = static_cast<u32>(indices.size() / 3U);

    std::vector<MeshletDescriptor> rawMeshlets{};
    std::vector<u32>               rawMeshletVerts{};
    std::vector<u8>                rawMeshletTris{};
    rawMeshlets.reserve((totalTris + kMaxChunkTris - 1U) / kMaxChunkTris);
    rawMeshletVerts.reserve(static_cast<usize>(totalTris) * 3U);
    rawMeshletTris.reserve(static_cast<usize>(totalTris) * 4U);

    u32 triCursor = 0U;
    while (triCursor < totalTris) {
        const u32 chunkTris = std::min(kMaxChunkTris, totalTris - triCursor);
        MeshletDescriptor desc{};
        desc.vertexOffset      = static_cast<u32>(rawMeshletVerts.size());
        desc.triangleOffset    = static_cast<u32>(rawMeshletTris.size()); // Always multiple of 4
        desc.vertexCount       = chunkTris * 3U;
        desc.triangleCount     = chunkTris;
        desc.boundingSphere    = boundingSphere;
        desc.coneApexAndCutoff = Vec4{0.0f, 0.0f, 0.0f, 1.0f}; // Disable cone cull on raw fallback
        desc.coneAxisAndPad    = Vec4{0.0f, 0.0f, 0.0f, 0.0f};

        for (u32 t = 0U; t < chunkTris; ++t) {
            const usize baseIdx = static_cast<usize>(triCursor + t) * 3U;
            rawMeshletVerts.push_back(indices[baseIdx + 0U]);
            rawMeshletVerts.push_back(indices[baseIdx + 1U]);
            rawMeshletVerts.push_back(indices[baseIdx + 2U]);
            rawMeshletTris.push_back(static_cast<u8>(t * 3U + 0U));
            rawMeshletTris.push_back(static_cast<u8>(t * 3U + 1U));
            rawMeshletTris.push_back(static_cast<u8>(t * 3U + 2U));
        }
        while ((rawMeshletTris.size() % 4U) != 0U) {
            rawMeshletTris.push_back(0U);
        }

        rawMeshlets.push_back(desc);
        triCursor += chunkTris;
    }

    outMeshletCount = static_cast<u32>(rawMeshlets.size());
    AppendMeshletsToGlobalPool(vertices,
                               rawMeshlets,
                               rawMeshletVerts,
                               rawMeshletTris,
                               outVertexBase,
                               outMeshletBase,
                               outMeshletVertexBase,
                               outMeshletTriangleBaseByte);
}

bool ForwardPlusRenderer::FlushGlobalGeometryPool() noexcept {
    if (m_device == nullptr) {
        return false;
    }
    if (m_globalVertices.empty() || m_globalIndices.empty() || m_globalMeshlets.empty() ||
        m_globalMeshletFirstIndices.empty() || m_globalMeshInfos.empty() ||
        m_globalMeshletVertices.empty() || m_globalMeshletTrianglesU32.empty()) {
        return true;
    }

    const bool buffersReady = !m_globalGeometryDirty &&
                              m_globalVertexBuffer.IsValid() &&
                              m_globalIndexBuffer.IsValid() &&
                              m_globalMeshletBuffer.IsValid() &&
                              m_globalMeshletFirstIndexBuffer.IsValid() &&
                              m_globalMeshInfoBuffer.IsValid() &&
                              m_globalMeshletVertexBuffer.IsValid() &&
                              m_globalMeshletTriangleBuffer.IsValid();
    const bool cullBindingsReady = !m_gpuCulling.IsInitialized() || m_gpuCulling.HasGeometryBindings();
    const bool indirectMeshBindingsReady =
        !m_forwardPlusPass.SupportsIndirectMeshShaders() ||
        !m_gpuCulling.IsInitialized() ||
        m_indirectMeshGeometryBound;
    if (buffersReady && cullBindingsReady && indirectMeshBindingsReady) {
        return true;
    }

    m_device->WaitIdle();

    if (!buffersReady) {
        m_indirectMeshGeometryBound = false;
        DestroyBufferIfValid(*m_device, m_globalMeshInfoBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletFirstIndexBuffer);
        DestroyBufferIfValid(*m_device, m_globalIndexBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletTriangleBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletVertexBuffer);
        DestroyBufferIfValid(*m_device, m_globalMeshletBuffer);
        DestroyBufferIfValid(*m_device, m_globalVertexBuffer);

        const usize vbBytes   = m_globalVertices.size() * sizeof(Vertex3D);
        const usize ibBytes   = m_globalIndices.size() * sizeof(u32);
        const usize mbBytes   = m_globalMeshlets.size() * sizeof(MeshletDescriptor);
        const usize fiBytes   = m_globalMeshletFirstIndices.size() * sizeof(u32);
        const usize infoBytes = m_globalMeshInfos.size() * sizeof(GpuCullMeshInfo);
        const usize mvbBytes  = m_globalMeshletVertices.size() * sizeof(u32);
        const usize mtbBytes  = m_globalMeshletTrianglesU32.size() * sizeof(u32);

        m_globalVertexBuffer = m_device->CreateBuffer(RhiBufferDesc{
            vbBytes,
            RhiBufferUsage::Vertex | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshVertexBuffer"
        });
        m_globalIndexBuffer = m_device->CreateBuffer(RhiBufferDesc{
            ibBytes,
            RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshIndexBuffer"
        });
        m_globalMeshletBuffer = m_device->CreateBuffer(RhiBufferDesc{
            mbBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshletSSBO"
        });
        m_globalMeshletFirstIndexBuffer = m_device->CreateBuffer(RhiBufferDesc{
            fiBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshletFirstIndexSSBO"
        });
        m_globalMeshInfoBuffer = m_device->CreateBuffer(RhiBufferDesc{
            infoBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshInfoSSBO"
        });
        m_globalMeshletVertexBuffer = m_device->CreateBuffer(RhiBufferDesc{
            mvbBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshletVertexSSBO"
        });
        m_globalMeshletTriangleBuffer = m_device->CreateBuffer(RhiBufferDesc{
            mtbBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "GlobalMeshletTriangleSSBO"
        });

        if (!m_globalVertexBuffer.IsValid() || !m_globalIndexBuffer.IsValid() ||
            !m_globalMeshletBuffer.IsValid() || !m_globalMeshletFirstIndexBuffer.IsValid() ||
            !m_globalMeshInfoBuffer.IsValid() || !m_globalMeshletVertexBuffer.IsValid() ||
            !m_globalMeshletTriangleBuffer.IsValid() ||
            !m_device->UploadBufferData(m_globalVertexBuffer, m_globalVertices.data(), vbBytes, 0U) ||
            !m_device->UploadBufferData(m_globalIndexBuffer, m_globalIndices.data(), ibBytes, 0U) ||
            !m_device->UploadBufferData(m_globalMeshletBuffer, m_globalMeshlets.data(), mbBytes, 0U) ||
            !m_device->UploadBufferData(m_globalMeshletFirstIndexBuffer, m_globalMeshletFirstIndices.data(), fiBytes, 0U) ||
            !m_device->UploadBufferData(m_globalMeshInfoBuffer, m_globalMeshInfos.data(), infoBytes, 0U) ||
            !m_device->UploadBufferData(m_globalMeshletVertexBuffer, m_globalMeshletVertices.data(), mvbBytes, 0U) ||
            !m_device->UploadBufferData(m_globalMeshletTriangleBuffer, m_globalMeshletTrianglesU32.data(), mtbBytes, 0U)) {
            DestroyBufferIfValid(*m_device, m_globalMeshInfoBuffer);
            DestroyBufferIfValid(*m_device, m_globalMeshletFirstIndexBuffer);
            DestroyBufferIfValid(*m_device, m_globalIndexBuffer);
            DestroyBufferIfValid(*m_device, m_globalMeshletTriangleBuffer);
            DestroyBufferIfValid(*m_device, m_globalMeshletVertexBuffer);
            DestroyBufferIfValid(*m_device, m_globalMeshletBuffer);
            DestroyBufferIfValid(*m_device, m_globalVertexBuffer);
            return false;
        }

        m_globalVertexBufferBytes          = vbBytes;
        m_globalIndexBufferBytes           = ibBytes;
        m_globalMeshletBufferBytes         = mbBytes;
        m_globalMeshletFirstIndexBytes     = fiBytes;
        m_globalMeshInfoBufferBytes        = infoBytes;
        m_globalMeshletVertexBufferBytes   = mvbBytes;
        m_globalMeshletTriangleBufferBytes = mtbBytes;
        m_globalGeometryDirty              = false;
        m_meshGeometryBindingNeedsUpdate.fill(true);
    }

    if (m_gpuCulling.IsInitialized()) {
        if (!m_gpuCulling.UpdateGeometryBindings(m_globalMeshInfoBuffer,
                                                 m_globalMeshletBuffer,
                                                 m_globalMeshletFirstIndexBuffer)) {
            return false;
        }
    }

    if (m_forwardPlusPass.SupportsIndirectMeshShaders() && m_gpuCulling.IsInitialized() && !m_indirectMeshGeometryBound) {
        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (!m_forwardPlusPass.UpdateIndirectMeshShaderBuffers(f,
                                                                   m_gpuCulling.GetInstanceBuffer(f),
                                                                   m_gpuCulling.GetVisibleDrawBuffer(f),
                                                                   m_gpuCulling.GetCountAndStatsBuffer(f),
                                                                   m_gpuCulling.GetPhase2VisibleDrawBuffer(f),
                                                                   m_gpuCulling.GetPhase2CountAndStatsBuffer(f),
                                                                   m_globalMeshInfoBuffer,
                                                                   m_globalVertexBuffer,
                                                                   m_globalMeshletBuffer,
                                                                   m_globalMeshletVertexBuffer,
                                                                   m_globalMeshletTriangleBuffer)) {
                return false;
            }
        }
        m_indirectMeshGeometryBound = true;
    }

    return true;
}

bool ForwardPlusRenderer::EnsureMeshShaderBuffersReady(u32 slot, u32 requiredObjectCount) noexcept {
    if (!SupportsMeshShaderPath() || m_device == nullptr) {
        return false;
    }
    if (m_globalVertices.empty() || m_globalMeshlets.empty() ||
        m_globalMeshletVertices.empty() || m_globalMeshletTrianglesU32.empty()) {
        return false;
    }

    if (!FlushGlobalGeometryPool()) {
        return false;
    }

    const u32  safeSlot        = slot % kRgMaxFramesInFlight;
    const u32  targetObjCap    = std::max<u32>(requiredObjectCount, 256U);
    const bool needFrameResize = !m_meshFrameObjectBuffers[safeSlot].IsValid() ||
                                 (m_meshFrameObjectCapacities[safeSlot] < targetObjCap);

    if (!needFrameResize && !m_meshGeometryBindingNeedsUpdate[safeSlot]) {
        return true;
    }

    m_device->WaitIdle();

    if (needFrameResize) {
        const u32 newCap = std::max(targetObjCap, m_meshFrameObjectCapacities[safeSlot] * 2U);
        const usize bufBytes = sizeof(GpuMeshShaderFrameHeader) +
                               static_cast<usize>(newCap) * sizeof(GpuMeshShaderDrawObject);
        DestroyBufferIfValid(*m_device, m_meshFrameObjectBuffers[safeSlot]);
        m_meshFrameObjectBuffers[safeSlot] = m_device->CreateBuffer(RhiBufferDesc{
            bufBytes,
            RhiBufferUsage::Storage,
            RhiMemoryUsage::CpuToGpu,
            "MeshShaderFrameAndObjectsSSBO"
        });
        if (!m_meshFrameObjectBuffers[safeSlot].IsValid()) {
            m_meshFrameObjectCapacities[safeSlot] = 0U;
            return false;
        }
        m_meshFrameObjectCapacities[safeSlot]      = newCap;
        m_meshGeometryBindingNeedsUpdate[safeSlot] = true;
    }

    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        if (m_meshGeometryBindingNeedsUpdate[f] && m_meshFrameObjectBuffers[f].IsValid()) {
            if (!m_forwardPlusPass.UpdateMeshShaderGeometryBindings(f,
                                                                    m_meshFrameObjectBuffers[f],
                                                                    m_globalVertexBuffer,
                                                                    m_globalMeshletBuffer,
                                                                    m_globalMeshletVertexBuffer,
                                                                    m_globalMeshletTriangleBuffer)) {
                return false;
            }
            m_meshGeometryBindingNeedsUpdate[f] = false;
        }
    }

    return true;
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
    m_iblDesc                   = config.iblDesc;
    m_enableGpuTimestamps       = config.enableGpuTimestamps;
    m_enableMeshletOptimization = config.enableMeshletOptimization;
    m_meshOptimizeOptions       = config.meshOptimizeOptions;
    m_lastIblEnabled            = true;
    m_lastIblIntensity          = 1.0f;
    m_frameCounter              = 0ULL;
    m_entityLodCache.clear();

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

        // Opportunistic VK_EXT_mesh_shader initialization (ADR-004 / ADR-005):
        // enabled ONLY when GPU supports it, TierPolicy allows it, and all 3 .spv modules are present.
        if (device.GetGpuCapabilities().supportsMeshShaders &&
            m_tierPolicy.allowMeshShaders &&
            shaders.HasMeshShaders()) {
            if (m_forwardPlusPass.InitializeMeshShaders(m_clusterSystem,
                                                        m_materials.GetLayout(),
                                                        m_shadowPass.GetSetLayout(),
                                                        shaders.meshletTask,
                                                        shaders.meshletMesh,
                                                        shaders.meshletDepthMesh)) {
                IX_LOG_INFO("ForwardPlusRenderer", "Opportunistic VK_EXT_mesh_shader path enabled.");
            } else {
                IX_LOG_WARN("ForwardPlusRenderer",
                            "Opportunistic VK_EXT_mesh_shader initialization failed; falling back to PrimaryVertex.");
            }
        }

        // Universal GPU-driven culling + DrawIndexedIndirect[Count] path (optional when the 3 .spv modules exist)
        if (shaders.HasGpuDrivenShaders()) {
            GpuCullingSystem::Config cullCfg{};
            const bool isTier2        = (m_tierPolicy.tier == TierLevel::Tier2);
            cullCfg.maxInstances      = (config.maxGpuCullInstances > 0U)
                                            ? config.maxGpuCullInstances
                                            : (isTier2 ? 8192U : 4096U);
            cullCfg.maxDrawsPerBucket = (config.maxGpuCullDrawsPerBucket > 0U)
                                            ? config.maxGpuCullDrawsPerBucket
                                            : (isTier2 ? 131072U : 32768U);

            const bool cullOk = m_gpuCulling.Initialize(device, shaders.gpuCullMeshletsComp, cullCfg);
            const bool passOk = cullOk &&
                                m_forwardPlusPass.InitializeGpuDriven(m_clusterSystem,
                                                                      m_materials.GetLayout(),
                                                                      m_shadowPass.GetSetLayout(),
                                                                      shaders.forwardPlusGpuDrivenVert,
                                                                      shaders.depthPrepassGpuDrivenVert,
                                                                      shaders.forwardPlusBindlessFrag);
            bool boundOk = passOk;
            if (boundOk) {
                for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
                    if (!m_forwardPlusPass.UpdateGpuDrivenBuffers(f,
                                                                  m_gpuCulling.GetInstanceBuffer(f),
                                                                  m_gpuCulling.GetVisibleDrawBuffer(f)) ||
                        !m_forwardPlusPass.UpdateGpuDrivenPhase2Buffers(f,
                                                                        m_gpuCulling.GetInstanceBuffer(f),
                                                                        m_gpuCulling.GetPhase2VisibleDrawBuffer(f))) {
                        boundOk = false;
                        break;
                    }
                }
            }
            if (boundOk) {
                IX_LOG_INFO("ForwardPlusRenderer",
                            "GPU-driven PrimaryVertexGpuDriven path enabled (drawIndirectCount=%s, maxInst=%u, maxDrawsPerBucket=%u).",
                            device.GetGpuCapabilities().supportsDrawIndirectCount ? "ON" : "FALLBACK",
                            cullCfg.maxInstances,
                            cullCfg.maxDrawsPerBucket);
            } else {
                m_gpuCulling.Shutdown();
                IX_LOG_WARN("ForwardPlusRenderer",
                            "GPU-driven path initialization failed; PrimaryVertex remains active.");
            }
        }

        // Optional Indirect VK_EXT_mesh_shader path (shares GpuCullingSystem + Hi-Z Two-Phase)
        if (device.GetGpuCapabilities().supportsMeshShaders &&
            m_tierPolicy.allowMeshShaders &&
            m_forwardPlusPass.SupportsMeshShaders() &&
            m_gpuCulling.IsInitialized() &&
            m_forwardPlusPass.SupportsGpuDriven() &&
            shaders.HasIndirectMeshShaders()) {
            if (m_forwardPlusPass.InitializeIndirectMeshShaders(m_materials.GetLayout(),
                                                                shaders.meshletIndirectTask,
                                                                shaders.meshletIndirectMesh,
                                                                shaders.meshletIndirectDepthMesh,
                                                                shaders.forwardPlusBindlessFrag)) {
                IX_LOG_INFO("ForwardPlusRenderer",
                            "Opportunistic indirect VK_EXT_mesh_shader path (MeshShaderIndirect) enabled.");
            } else {
                IX_LOG_WARN("ForwardPlusRenderer",
                            "Indirect VK_EXT_mesh_shader initialization failed; falling back to PrimaryVertexGpuDriven.");
            }
        }

        // Optional Hi-Z Depth Pyramid pass (enabled when hiz_downsample.comp.spv is present)
        if (!shaders.hiZDownsampleComp.empty()) {
            if (m_hiZPass.Initialize(device, shaders.hiZDownsampleComp, m_width, m_height)) {
                IX_LOG_INFO("ForwardPlusRenderer",
                            "HiZPyramidPass initialized (%ux%u, %u mips).",
                            m_hiZPass.GetWidth(),
                            m_hiZPass.GetHeight(),
                            m_hiZPass.GetMipCount());
            } else {
                IX_LOG_WARN("ForwardPlusRenderer",
                            "HiZPyramidPass initialization failed; Hi-Z occlusion culling unavailable.");
            }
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
        m_meshObjectsScratch.reserve(512U);
        m_meshDispatchScratch.reserve(512U);
        m_gpuCullInstancesScratch.reserve(512U);
        m_meshFrameObjectCapacities.fill(0U);
        m_meshGeometryBindingNeedsUpdate.fill(true);
        m_gpuDrivenSlotSubmitted.fill(false);
        m_gpuDrivenPhase2Submitted.fill(false);
        m_latestGpuCullStats         = GpuCullStats{};
        m_lastGpuDrivenSlot          = 0U;
        m_hasGpuDrivenFrameSubmitted = false;
        m_hiZSlotView.fill(Mat4{1.0f});
        m_hiZSlotProj.fill(Mat4{1.0f});
        m_prevCullView               = Mat4{1.0f};
        m_prevCullProj               = Mat4{1.0f};
        m_hasPrevCullMatrix          = false;
        m_lastBuiltHiZSlot           = 0U;
        m_hasBuiltHiZSlot            = false;
        m_cullCameraFrozen           = false;
        m_frozenCullCamera           = Camera{};
        m_frozenCullFrustum          = Frustum{};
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
            DestroyBufferIfValid(*m_device, mesh.meshletTriangleBuffer);
            DestroyBufferIfValid(*m_device, mesh.meshletVertexBuffer);
            DestroyBufferIfValid(*m_device, mesh.meshletBuffer);
            DestroyBufferIfValid(*m_device, mesh.indexBuffer);
            DestroyBufferIfValid(*m_device, mesh.vertexBuffer);
        }
        m_meshes.clear();
        m_materialRecords.clear();
        m_entityLodCache.clear();

        if (m_renderGraph) {
            m_renderGraph->Shutdown();
            m_renderGraph.reset();
        }

        DestroyMeshShaderBuffers();
        DestroyHdrTargets();
        m_postProcess.Shutdown();
        m_hiZPass.Shutdown();
        m_gpuCulling.Shutdown();
        m_forwardPlusPass.Shutdown();
        m_shadowPass.Shutdown();
        m_clusterSystem.Shutdown();
        m_materials.Shutdown();
        m_iblResources.Destroy(*m_device);
    }

    m_globalVertices.clear();
    m_globalIndices.clear();
    m_globalMeshlets.clear();
    m_globalMeshletFirstIndices.clear();
    m_globalMeshInfos.clear();
    m_globalMeshletVertices.clear();
    m_globalMeshletTrianglesU32.clear();
    m_globalGeometryDirty = false;
    m_meshObjectsScratch.clear();
    m_meshDispatchScratch.clear();
    m_gpuCullInstancesScratch.clear();
    m_meshFrameUploadStaging.clear();
    m_meshFrameObjectCapacities.fill(0U);
    m_meshGeometryBindingNeedsUpdate.fill(true);
    m_gpuDrivenSlotSubmitted.fill(false);
    m_gpuDrivenPhase2Submitted.fill(false);
    m_latestGpuCullStats         = GpuCullStats{};
    m_lastGpuDrivenSlot          = 0U;
    m_hasGpuDrivenFrameSubmitted = false;
    m_hiZSlotView.fill(Mat4{1.0f});
    m_hiZSlotProj.fill(Mat4{1.0f});
    m_prevCullView               = Mat4{1.0f};
    m_prevCullProj               = Mat4{1.0f};
    m_hasPrevCullMatrix          = false;
    m_lastBuiltHiZSlot           = 0U;
    m_hasBuiltHiZSlot            = false;
    m_cullCameraFrozen           = false;
    m_frozenCullCamera           = Camera{};
    m_frozenCullFrustum          = Frustum{};

    m_iblBrdfSpirv.clear();
    m_iblEquirectSpirv.clear();
    m_iblIrradianceSpirv.clear();
    m_iblPrefilterSpirv.clear();
    m_localLightsScratch.clear();
    m_drawItemsScratch.clear();
    m_shadowItemsScratch.clear();
    m_frameCpuStats.fill(FrameCpuStats{});

    m_device       = nullptr;
    m_initialized  = false;
    m_width        = 0U;
    m_height       = 0U;
    m_frameCounter = 0ULL;
    m_entityLodCache.clear();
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

    if (m_hiZPass.IsInitialized()) {
        if (!m_hiZPass.Resize(newWidth, newHeight)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "OnResize failed to resize HiZPyramidPass (%ux%u).", newWidth, newHeight);
            return false;
        }
    }
    m_hasPrevCullMatrix = false;
    m_hasBuiltHiZSlot   = false;
    m_lastBuiltHiZSlot  = 0U;

    return true;
}

u32 ForwardPlusRenderer::RegisterOptimizedMesh(const OptimizedMeshData& optimizedMesh) noexcept {
    if (!m_initialized || m_device == nullptr) {
        return 0U;
    }

    std::string valErr{};
    if (!ValidateOptimizedMeshIntegrity(optimizedMesh, &valErr)) {
        IX_LOG_WARN("ForwardPlusRenderer",
                    "RegisterOptimizedMesh rejected invalid OptimizedMeshData: %s",
                    valErr.empty() ? "validation failed" : valErr.c_str());
        return 0U;
    }

    RhiBufferHandle vb{};
    RhiBufferHandle ib{};
    RhiBufferHandle mb{};
    RhiBufferHandle mvb{};
    RhiBufferHandle mtb{};

    auto cleanupBuffers = [&]() noexcept {
        DestroyBufferIfValid(*m_device, mtb);
        DestroyBufferIfValid(*m_device, mvb);
        DestroyBufferIfValid(*m_device, mb);
        DestroyBufferIfValid(*m_device, ib);
        DestroyBufferIfValid(*m_device, vb);
    };

    try {
        // 1. Expand u32 index buffer contiguously in strict LOD -> Meshlet -> Triangle order
        std::vector<u32>             expandedIndices{};
        std::vector<GpuMeshLodEntry> lodEntries{};
        std::vector<GpuMeshletEntry> meshletEntries{};

        expandedIndices.reserve(optimizedMesh.lodIndices.size());
        lodEntries.reserve(optimizedMesh.lods.size());
        meshletEntries.reserve(optimizedMesh.meshlets.size());

        for (const MeshLodLevel& srcLod : optimizedMesh.lods) {
            GpuMeshLodEntry lodEntry{};
            lodEntry.expandedIndexOffset = static_cast<u32>(expandedIndices.size());
            lodEntry.meshletOffset       = static_cast<u32>(meshletEntries.size());
            lodEntry.meshletCount        = srcLod.meshletCount;
            lodEntry.screenError         = srcLod.screenError;

            for (u32 m = 0U; m < srcLod.meshletCount; ++m) {
                const MeshletDescriptor& desc = optimizedMesh.meshlets[srcLod.meshletOffset + m];

                GpuMeshletEntry me{};
                me.expandedIndexOffset = static_cast<u32>(expandedIndices.size());
                me.expandedIndexCount  = desc.triangleCount * 3U;
                me.boundingSphere      = desc.boundingSphere;
                me.coneApexAndCutoff   = desc.coneApexAndCutoff;
                me.coneAxisAndPad      = desc.coneAxisAndPad;

                for (u32 t = 0U; t < desc.triangleCount; ++t) {
                    const usize triBase = static_cast<usize>(desc.triangleOffset) + static_cast<usize>(t) * 3U;
                    const u32   i0      = optimizedMesh.meshletVertices[desc.vertexOffset + optimizedMesh.meshletTriangles[triBase + 0U]];
                    const u32   i1      = optimizedMesh.meshletVertices[desc.vertexOffset + optimizedMesh.meshletTriangles[triBase + 1U]];
                    const u32   i2      = optimizedMesh.meshletVertices[desc.vertexOffset + optimizedMesh.meshletTriangles[triBase + 2U]];
                    expandedIndices.push_back(i0);
                    expandedIndices.push_back(i1);
                    expandedIndices.push_back(i2);
                }

                meshletEntries.push_back(me);
            }

            lodEntry.expandedIndexCount = static_cast<u32>(expandedIndices.size()) - lodEntry.expandedIndexOffset;
            lodEntries.push_back(lodEntry);
        }

        if (expandedIndices.empty() || lodEntries.empty() || meshletEntries.empty()) {
            return 0U;
        }

        // 2. Allocate and upload GPU buffers (including meshlet SSBOs ready for M7-3 / Month 8)
        const usize vbBytes  = optimizedMesh.vertices.size() * sizeof(Vertex3D);
        const usize ibBytes  = expandedIndices.size() * sizeof(u32);
        const usize mbBytes  = optimizedMesh.meshlets.size() * sizeof(MeshletDescriptor);
        const usize mvbBytes = optimizedMesh.meshletVertices.size() * sizeof(u32);
        const usize mtbBytes = optimizedMesh.meshletTriangles.size() * sizeof(u8);

        const char* baseName = optimizedMesh.name.empty() ? "ForwardPlusOptMesh" : optimizedMesh.name.c_str();

        vb = m_device->CreateBuffer(RhiBufferDesc{
            vbBytes,
            RhiBufferUsage::Vertex | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            baseName
        });
        ib = m_device->CreateBuffer(RhiBufferDesc{
            ibBytes,
            RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            baseName
        });
        mb = m_device->CreateBuffer(RhiBufferDesc{
            mbBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "ForwardPlusMeshletsSSBO"
        });
        mvb = m_device->CreateBuffer(RhiBufferDesc{
            mvbBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "ForwardPlusMeshletVerticesSSBO"
        });
        mtb = m_device->CreateBuffer(RhiBufferDesc{
            mtbBytes,
            RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
            RhiMemoryUsage::GpuOnly,
            "ForwardPlusMeshletTrianglesSSBO"
        });

        if (!vb.IsValid() || !ib.IsValid() || !mb.IsValid() || !mvb.IsValid() || !mtb.IsValid()) {
            cleanupBuffers();
            return 0U;
        }

        if (!m_device->UploadBufferData(vb, optimizedMesh.vertices.data(), vbBytes, 0U) ||
            !m_device->UploadBufferData(ib, expandedIndices.data(), ibBytes, 0U) ||
            !m_device->UploadBufferData(mb, optimizedMesh.meshlets.data(), mbBytes, 0U) ||
            !m_device->UploadBufferData(mvb, optimizedMesh.meshletVertices.data(), mvbBytes, 0U) ||
            !m_device->UploadBufferData(mtb, optimizedMesh.meshletTriangles.data(), mtbBytes, 0U)) {
            cleanupBuffers();
            return 0U;
        }

        GpuMeshEntry entry{};
        entry.vertexBuffer          = vb;
        entry.indexBuffer           = ib;
        entry.meshletBuffer         = mb;
        entry.meshletVertexBuffer   = mvb;
        entry.meshletTriangleBuffer = mtb;
        entry.indexCount            = lodEntries[0].expandedIndexCount;
        entry.localBounds           = optimizedMesh.localBounds;
        entry.boundingSphere        = optimizedMesh.boundingSphere;

        AppendMeshletsToGlobalPool(optimizedMesh.vertices,
                                   optimizedMesh.meshlets,
                                   optimizedMesh.meshletVertices,
                                   optimizedMesh.meshletTriangles,
                                   entry.globalVertexBaseOffset,
                                   entry.globalMeshletBaseOffset,
                                   entry.globalMeshletVertexBaseOffset,
                                   entry.globalMeshletTriangleBaseByteOffset);

        for (usize l = 0U; l < lodEntries.size(); ++l) {
            lodEntries[l].globalMeshletOffset = entry.globalMeshletBaseOffset + optimizedMesh.lods[l].meshletOffset;
            lodEntries[l].globalMeshletCount  = optimizedMesh.lods[l].meshletCount;
        }

        entry.lods               = std::move(lodEntries);
        entry.meshlets           = std::move(meshletEntries);
        entry.lodQueryProxy.lods = optimizedMesh.lods;

        GpuCullMeshInfo meshInfo{};
        meshInfo.globalVertexOffset             = entry.globalVertexBaseOffset;
        meshInfo.lodCount                       = std::min<u32>(static_cast<u32>(entry.lods.size()), kMaxMeshLodLevels);
        meshInfo.globalMeshletVertexOffset      = entry.globalMeshletVertexBaseOffset;
        meshInfo.globalMeshletTriangleU32Offset = entry.globalMeshletTriangleBaseByteOffset >> 2U;
        meshInfo.localBoundingSphere            = entry.boundingSphere;
        for (u32 l = 0U; l < meshInfo.lodCount; ++l) {
            meshInfo.lodMeshletOffset[l] = entry.lods[l].globalMeshletOffset;
            meshInfo.lodMeshletCount[l]  = entry.lods[l].globalMeshletCount;
            meshInfo.lodScreenError[l]   = entry.lods[l].screenError;
        }
        m_globalMeshInfos.reserve(m_meshes.size() + 1U);
        m_meshes.reserve(m_meshes.size() + 1U);
        m_globalMeshInfos.push_back(meshInfo);
        m_meshes.push_back(std::move(entry));
        return static_cast<u32>(m_meshes.size()); // 1-based ID
    } catch (...) {
        cleanupBuffers();
        return 0U;
    }
}

u32 ForwardPlusRenderer::RegisterMesh(const MeshData& mesh) noexcept {
    if (!m_initialized || m_device == nullptr || !mesh.IsValid()) {
        return 0U;
    }

    if (m_enableMeshletOptimization) {
        OptimizedMeshData optimized{};
        if (BuildOptimizedMesh(mesh, optimized, m_meshOptimizeOptions)) {
            const u32 optId = RegisterOptimizedMesh(optimized);
            if (optId != 0U) {
                return optId;
            }
        }
    }

    const usize vbBytes = mesh.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = mesh.indices.size() * sizeof(u32);

    const char* name = mesh.name.empty() ? "ForwardPlusMesh" : mesh.name.c_str();
    const RhiBufferHandle vb = m_device->CreateBuffer(RhiBufferDesc{
        vbBytes,
        RhiBufferUsage::Vertex | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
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
        const u32  idxCount = static_cast<u32>(mesh.indices.size());
        const Vec4 sphere   = ComputeBoundingSphereFromAabb(mesh.localBounds);

        GpuMeshEntry entry{};
        entry.vertexBuffer   = vb;
        entry.indexBuffer    = ib;
        entry.indexCount     = idxCount;
        entry.localBounds    = mesh.localBounds;
        entry.boundingSphere = sphere;

        u32 globalMeshletCount = 0U;
        AppendRawFallbackToGlobalPool(mesh.vertices,
                                      mesh.indices,
                                      sphere,
                                      entry.globalVertexBaseOffset,
                                      entry.globalMeshletBaseOffset,
                                      globalMeshletCount,
                                      entry.globalMeshletVertexBaseOffset,
                                      entry.globalMeshletTriangleBaseByteOffset);

        entry.lods.push_back(GpuMeshLodEntry{
            0U, idxCount, 0U, 1U, entry.globalMeshletBaseOffset, globalMeshletCount, 0.0f
        });
        entry.meshlets.push_back(GpuMeshletEntry{0U, idxCount, sphere, Vec4{0.0f, 0.0f, 0.0f, 1.0f}, Vec4{0.0f, 0.0f, 0.0f, 0.0f}});
        entry.lodQueryProxy.lods.push_back(MeshLodLevel{0U, idxCount, 0U, 1U, 0.0f, 0U});

        GpuCullMeshInfo meshInfo{};
        meshInfo.globalVertexOffset             = entry.globalVertexBaseOffset;
        meshInfo.lodCount                       = 1U;
        meshInfo.globalMeshletVertexOffset      = entry.globalMeshletVertexBaseOffset;
        meshInfo.globalMeshletTriangleU32Offset = entry.globalMeshletTriangleBaseByteOffset >> 2U;
        meshInfo.localBoundingSphere            = entry.boundingSphere;
        meshInfo.lodMeshletOffset[0] = entry.globalMeshletBaseOffset;
        meshInfo.lodMeshletCount[0]  = globalMeshletCount;
        meshInfo.lodScreenError[0]   = 0.0f;
        m_globalMeshInfos.reserve(m_meshes.size() + 1U);
        m_meshes.reserve(m_meshes.size() + 1U);
        m_globalMeshInfos.push_back(meshInfo);
        m_meshes.push_back(std::move(entry));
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

    if (meshView.HasMeshletsAndLods()) {
        if (meshView.meshletVertices.empty() || meshView.meshletTriangles.empty()) {
            return 0U;
        }

        RhiBufferHandle vb{};
        RhiBufferHandle ib{};
        RhiBufferHandle mb{};
        RhiBufferHandle mvb{};
        RhiBufferHandle mtb{};

        auto cleanupBuffers = [&]() noexcept {
            DestroyBufferIfValid(*m_device, mtb);
            DestroyBufferIfValid(*m_device, mvb);
            DestroyBufferIfValid(*m_device, mb);
            DestroyBufferIfValid(*m_device, ib);
            DestroyBufferIfValid(*m_device, vb);
        };

        try {
            std::vector<GpuMeshLodEntry> lodEntries{};
            std::vector<GpuMeshletEntry> meshletEntries{};
            lodEntries.reserve(meshView.lods.size());
            meshletEntries.reserve(meshView.meshlets.size());

            for (const MeshLodLevel& srcLod : meshView.lods) {
                if (srcLod.meshletCount == 0U ||
                    static_cast<u64>(srcLod.meshletOffset) + static_cast<u64>(srcLod.meshletCount) >
                        static_cast<u64>(meshView.meshlets.size())) {
                    return 0U;
                }

                GpuMeshLodEntry lodEntry{};
                lodEntry.expandedIndexOffset = srcLod.indexOffset;
                lodEntry.expandedIndexCount  = srcLod.indexCount;
                lodEntry.meshletOffset       = static_cast<u32>(meshletEntries.size());
                lodEntry.meshletCount        = srcLod.meshletCount;
                lodEntry.screenError         = srcLod.screenError;

                u32 runningIndexOffset = srcLod.indexOffset;
                for (u32 m = 0U; m < srcLod.meshletCount; ++m) {
                    const MeshletDescriptor& desc = meshView.meshlets[static_cast<usize>(srcLod.meshletOffset) + m];
                    GpuMeshletEntry me{};
                    me.expandedIndexOffset = runningIndexOffset;
                    me.expandedIndexCount  = desc.triangleCount * 3U;
                    me.boundingSphere      = desc.boundingSphere;
                    me.coneApexAndCutoff   = desc.coneApexAndCutoff;
                    me.coneAxisAndPad      = desc.coneAxisAndPad;
                    runningIndexOffset    += me.expandedIndexCount;
                    meshletEntries.push_back(me);
                }

                lodEntries.push_back(lodEntry);
            }

            if (lodEntries.empty() || meshletEntries.empty()) {
                return 0U;
            }

            const usize vbBytes  = meshView.vertices.size() * sizeof(Vertex3D);
            const usize ibBytes  = meshView.indices.size() * sizeof(u32);
            const usize mbBytes  = meshView.meshlets.size() * sizeof(MeshletDescriptor);
            const usize mvbBytes = meshView.meshletVertices.size() * sizeof(u32);
            const usize mtbBytes = meshView.meshletTriangles.size() * sizeof(u8);

            vb = m_device->CreateBuffer(RhiBufferDesc{
                vbBytes,
                RhiBufferUsage::Vertex | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
                RhiMemoryUsage::GpuOnly,
                "ForwardPlusBakedMeshV2VB"
            });
            ib = m_device->CreateBuffer(RhiBufferDesc{
                ibBytes,
                RhiBufferUsage::Index | RhiBufferUsage::TransferDst,
                RhiMemoryUsage::GpuOnly,
                "ForwardPlusBakedMeshV2IB"
            });
            mb = m_device->CreateBuffer(RhiBufferDesc{
                mbBytes,
                RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
                RhiMemoryUsage::GpuOnly,
                "ForwardPlusBakedMeshletsSSBO"
            });
            mvb = m_device->CreateBuffer(RhiBufferDesc{
                mvbBytes,
                RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
                RhiMemoryUsage::GpuOnly,
                "ForwardPlusBakedMeshletVerticesSSBO"
            });
            mtb = m_device->CreateBuffer(RhiBufferDesc{
                mtbBytes,
                RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
                RhiMemoryUsage::GpuOnly,
                "ForwardPlusBakedMeshletTrianglesSSBO"
            });

            if (!vb.IsValid() || !ib.IsValid() || !mb.IsValid() || !mvb.IsValid() || !mtb.IsValid()) {
                cleanupBuffers();
                return 0U;
            }

            if (!m_device->UploadBufferData(vb, meshView.vertices.data(), vbBytes, 0U) ||
                !m_device->UploadBufferData(ib, meshView.indices.data(), ibBytes, 0U) ||
                !m_device->UploadBufferData(mb, meshView.meshlets.data(), mbBytes, 0U) ||
                !m_device->UploadBufferData(mvb, meshView.meshletVertices.data(), mvbBytes, 0U) ||
                !m_device->UploadBufferData(mtb, meshView.meshletTriangles.data(), mtbBytes, 0U)) {
                cleanupBuffers();
                return 0U;
            }

            GpuMeshEntry entry{};
            entry.vertexBuffer          = vb;
            entry.indexBuffer           = ib;
            entry.meshletBuffer         = mb;
            entry.meshletVertexBuffer   = mvb;
            entry.meshletTriangleBuffer = mtb;
            entry.indexCount            = lodEntries[0].expandedIndexCount;
            entry.localBounds           = meshView.localBounds;
            entry.boundingSphere        = meshView.boundingSphere;

            AppendMeshletsToGlobalPool(meshView.vertices,
                                       meshView.meshlets,
                                       meshView.meshletVertices,
                                       meshView.meshletTriangles,
                                       entry.globalVertexBaseOffset,
                                       entry.globalMeshletBaseOffset,
                                       entry.globalMeshletVertexBaseOffset,
                                       entry.globalMeshletTriangleBaseByteOffset);

            for (usize l = 0U; l < lodEntries.size(); ++l) {
                lodEntries[l].globalMeshletOffset = entry.globalMeshletBaseOffset + meshView.lods[l].meshletOffset;
                lodEntries[l].globalMeshletCount  = meshView.lods[l].meshletCount;
            }

            entry.lods     = std::move(lodEntries);
            entry.meshlets = std::move(meshletEntries);
            entry.lodQueryProxy.lods.assign(meshView.lods.begin(), meshView.lods.end());

            GpuCullMeshInfo meshInfo{};
            meshInfo.globalVertexOffset             = entry.globalVertexBaseOffset;
            meshInfo.lodCount                       = std::min<u32>(static_cast<u32>(entry.lods.size()), kMaxMeshLodLevels);
            meshInfo.globalMeshletVertexOffset      = entry.globalMeshletVertexBaseOffset;
            meshInfo.globalMeshletTriangleU32Offset = entry.globalMeshletTriangleBaseByteOffset >> 2U;
            meshInfo.localBoundingSphere            = entry.boundingSphere;
            for (u32 l = 0U; l < meshInfo.lodCount; ++l) {
                meshInfo.lodMeshletOffset[l] = entry.lods[l].globalMeshletOffset;
                meshInfo.lodMeshletCount[l]  = entry.lods[l].globalMeshletCount;
                meshInfo.lodScreenError[l]   = entry.lods[l].screenError;
            }
            m_globalMeshInfos.reserve(m_meshes.size() + 1U);
            m_meshes.reserve(m_meshes.size() + 1U);
            m_globalMeshInfos.push_back(meshInfo);
            m_meshes.push_back(std::move(entry));
            return static_cast<u32>(m_meshes.size()); // 1-based ID
        } catch (...) {
            cleanupBuffers();
            return 0U;
        }
    }

    const usize vbBytes = meshView.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = meshView.indices.size() * sizeof(u32);

    const RhiBufferHandle vb = m_device->CreateBuffer(RhiBufferDesc{
        vbBytes,
        RhiBufferUsage::Vertex | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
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
        const u32  idxCount = static_cast<u32>(meshView.indices.size());
        const Vec4 sphere   = ComputeBoundingSphereFromAabb(meshView.localBounds);

        GpuMeshEntry entry{};
        entry.vertexBuffer   = vb;
        entry.indexBuffer    = ib;
        entry.indexCount     = idxCount;
        entry.localBounds    = meshView.localBounds;
        entry.boundingSphere = sphere;

        u32 globalMeshletCount = 0U;
        AppendRawFallbackToGlobalPool(meshView.vertices,
                                      meshView.indices,
                                      sphere,
                                      entry.globalVertexBaseOffset,
                                      entry.globalMeshletBaseOffset,
                                      globalMeshletCount,
                                      entry.globalMeshletVertexBaseOffset,
                                      entry.globalMeshletTriangleBaseByteOffset);

        entry.lods.push_back(GpuMeshLodEntry{
            0U, idxCount, 0U, 1U, entry.globalMeshletBaseOffset, globalMeshletCount, 0.0f
        });
        entry.meshlets.push_back(GpuMeshletEntry{0U, idxCount, sphere, Vec4{0.0f, 0.0f, 0.0f, 1.0f}, Vec4{0.0f, 0.0f, 0.0f, 0.0f}});
        entry.lodQueryProxy.lods.push_back(MeshLodLevel{0U, idxCount, 0U, 1U, 0.0f, 0U});

        GpuCullMeshInfo meshInfo{};
        meshInfo.globalVertexOffset             = entry.globalVertexBaseOffset;
        meshInfo.lodCount                       = 1U;
        meshInfo.globalMeshletVertexOffset      = entry.globalMeshletVertexBaseOffset;
        meshInfo.globalMeshletTriangleU32Offset = entry.globalMeshletTriangleBaseByteOffset >> 2U;
        meshInfo.localBoundingSphere            = entry.boundingSphere;
        meshInfo.lodMeshletOffset[0] = entry.globalMeshletBaseOffset;
        meshInfo.lodMeshletCount[0]  = globalMeshletCount;
        meshInfo.lodScreenError[0]   = 0.0f;
        m_globalMeshInfos.reserve(m_meshes.size() + 1U);
        m_meshes.reserve(m_meshes.size() + 1U);
        m_globalMeshInfos.push_back(meshInfo);
        m_meshes.push_back(std::move(entry));
        return static_cast<u32>(m_meshes.size()); // 1-based ID
    } catch (...) {
        m_device->DestroyBuffer(ib);
        m_device->DestroyBuffer(vb);
        return 0U;
    }
}

u32 ForwardPlusRenderer::GetMeshLodCount(u32 meshAssetId) const noexcept {
    if (meshAssetId == 0U || static_cast<usize>(meshAssetId) > m_meshes.size()) {
        return 0U;
    }
    return static_cast<u32>(m_meshes[static_cast<usize>(meshAssetId - 1U)].lods.size());
}

u32 ForwardPlusRenderer::GetMeshTotalMeshletCount(u32 meshAssetId) const noexcept {
    if (meshAssetId == 0U || static_cast<usize>(meshAssetId) > m_meshes.size()) {
        return 0U;
    }
    return static_cast<u32>(m_meshes[static_cast<usize>(meshAssetId - 1U)].meshlets.size());
}

u32 ForwardPlusRenderer::GetMeshLodMeshletCount(u32 meshAssetId, u32 lodIndex) const noexcept {
    if (meshAssetId == 0U || static_cast<usize>(meshAssetId) > m_meshes.size()) {
        return 0U;
    }
    const GpuMeshEntry& mesh = m_meshes[static_cast<usize>(meshAssetId - 1U)];
    if (static_cast<usize>(lodIndex) >= mesh.lods.size()) {
        return 0U;
    }
    return mesh.lods[static_cast<usize>(lodIndex)].meshletCount;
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
            if (meshView.HasMeshletsAndLods()) {
                ++result.uploadedMeshV2Count;
                result.uploadedLodCount     += static_cast<u32>(meshView.lods.size());
                result.uploadedMeshletCount += static_cast<u32>(meshView.meshlets.size());
            }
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

    // 3. Collect renderable meshes: live LOD selection, CPU object frustum culling, and Primary vs. Mesh Shader submission
    m_drawItemsScratch.clear();
    m_shadowItemsScratch.clear();
    m_meshObjectsScratch.clear();
    m_meshDispatchScratch.clear();
    m_gpuCullInstancesScratch.clear();
    ++m_frameCounter;

    const bool wantIndirectMesh       = (config.geometryPath == GeometryPipelinePath::OpportunisticMeshShaderIndirect);
    const bool useIndirectMeshShaders = wantIndirectMesh && SupportsIndirectMeshShaderPath();
    const bool useGpuDrivenVertex     = !useIndirectMeshShaders &&
                                        ((config.geometryPath == GeometryPipelinePath::PrimaryVertexGpuDriven) ||
                                         wantIndirectMesh) &&
                                        SupportsGpuDrivenPath();
    const bool useGpuDriven           = useGpuDrivenVertex || useIndirectMeshShaders;
    const bool useMeshShaders         = !useGpuDriven &&
                                        (config.geometryPath == GeometryPipelinePath::Auto ||
                                         config.geometryPath == GeometryPipelinePath::OpportunisticMeshShader) &&
                                        SupportsMeshShaderPath();

    // Freeze Culling Camera state transitions (SceneUBO always uses live camera; culling uses frozen snapshot)
    if (config.freezeCullingCamera) {
        if (!m_cullCameraFrozen) {
            m_frozenCullCamera  = camera;
            m_frozenCullFrustum = camera.ComputeFrustum();
            m_cullCameraFrozen  = true;
        }
    } else if (m_cullCameraFrozen) {
        m_cullCameraFrozen  = false;
        m_hasPrevCullMatrix = false;
        m_hasBuiltHiZSlot   = false;
        if (m_hiZPass.IsInitialized()) {
            m_hiZPass.InvalidateHistory();
        }
    }

    const Camera& cullCamera      = m_cullCameraFrozen ? m_frozenCullCamera : camera;
    const Frustum frustum         = m_cullCameraFrozen ? m_frozenCullFrustum : camera.ComputeFrustum();
    const Vec3    cameraPos       = cullCamera.GetPosition();
    const Vec3    cameraForward   = cullCamera.GetForward();
    const bool    isOrthoCam      = (cullCamera.GetProjection() == CameraProjection::Orthographic);
    const f32     cameraFovY      = cullCamera.GetFovYRadians();
    const f32     viewportHeight  = static_cast<f32>(m_height);
    const u32     matCount        = m_materials.GetRegisteredMaterialCount();
    const bool    perMeshletMode  = (config.debugMode == ForwardPlusDebugMode::MeshletId);

    u32                                submittedMeshes = 0U;
    u32                                culledMeshes    = 0U;
    u32                                totalMeshlets   = 0U;
    u32                                visibleMeshlets = 0U;
    u32                                culledMeshlets  = 0U;
    u32                                visitedEntities = 0U;
    std::array<u32, kMaxMeshLodLevels> lodEntityCounts{};

    const auto meshView = scene.GetRegistry().view<const TransformComponent, const MeshComponent>();
    for (const Entity entity : meshView) {
        const auto& tfComp   = meshView.get<const TransformComponent>(entity);
        const auto& meshComp = meshView.get<const MeshComponent>(entity);
        if (!meshComp.visible || meshComp.meshAssetId == 0U ||
            static_cast<usize>(meshComp.meshAssetId) > m_meshes.size()) {
            continue;
        }

        const GpuMeshEntry& gpuMesh = m_meshes[static_cast<usize>(meshComp.meshAssetId - 1U)];
        if (gpuMesh.lods.empty()) {
            continue;
        }

        ++visitedEntities;
        const u32  matId = (meshComp.materialAssetId < matCount) ? meshComp.materialAssetId : 0U;
        const bool isDoubleSided =
            (static_cast<usize>(matId) < m_materialRecords.size()) ? m_materialRecords[matId].data.doubleSided : false;

        const Mat4& world    = tfComp.worldMatrix;
        const f32   sx       = glm::length(Vec3(world[0]));
        const f32   sy       = glm::length(Vec3(world[1]));
        const f32   sz       = glm::length(Vec3(world[2]));
        const f32   maxScale = std::max({sx, sy, sz});
        const f32   minScale = std::min({sx, sy, sz});
        const f32   det3     = glm::determinant(Mat3(world));

        const u32 lodCount = static_cast<u32>(gpuMesh.lods.size());
        const u32 entKey   = static_cast<u32>(entt::to_integral(entity));

        if (useGpuDriven) {
            const Vec3 localCenter{gpuMesh.boundingSphere.x, gpuMesh.boundingSphere.y, gpuMesh.boundingSphere.z};
            const Vec3 worldCenter = Vec3(world * Vec4(localCenter, 1.0f));
            const f32  worldRadius = gpuMesh.boundingSphere.w * maxScale;

            u32 prevLodForGpu = 0xFFFFFFFFU;
            if (const auto it = m_entityLodCache.find(entKey); it != m_entityLodCache.end()) {
                prevLodForGpu = it->second.lod;
            }

            // ShadowMapPass remains on the primary vertex path
            if (sunCastsShadows && m_shadowPass.IsActive()) {
                u32 shadowLod = 0U;
                if (config.forcedLod >= 0) {
                    shadowLod = std::min(static_cast<u32>(config.forcedLod), lodCount - 1U);
                } else if (config.enableLodSelection && lodCount > 1U) {
                    const f32 distance = std::max(glm::length(worldCenter - cameraPos) - worldRadius, 0.05f);
                    shadowLod = SelectMeshLodByProjectedError(gpuMesh.lodQueryProxy,
                                                              distance,
                                                              maxScale,
                                                              cameraFovY,
                                                              viewportHeight,
                                                              config.lodMaxPixelError,
                                                              (prevLodForGpu == 0xFFFFFFFFU) ? 0U : prevLodForGpu,
                                                              config.lodHysteresis);
                    shadowLod = std::min(shadowLod, lodCount - 1U);
                }
                const GpuMeshLodEntry& shadowLodEntry = gpuMesh.lods[static_cast<usize>(shadowLod)];
                ShadowDrawItem shadowItem{};
                shadowItem.vertexBuffer  = gpuMesh.vertexBuffer;
                shadowItem.indexBuffer   = gpuMesh.indexBuffer;
                shadowItem.indexCount    = shadowLodEntry.expandedIndexCount;
                shadowItem.firstIndex    = shadowLodEntry.expandedIndexOffset;
                shadowItem.useU16Indices = false;
                shadowItem.model         = world;
                shadowItem.doubleSided   = isDoubleSided;
                m_shadowItemsScratch.push_back(shadowItem);
            }

            const ObjectPushConstants basePc = BuildObjectPushConstants(world);
            const bool isUniformScale        = (det3 > 0.0f) &&
                                               (minScale > 1e-5f) &&
                                               ((maxScale / minScale) <= 1.05f);

            GpuCullInstance inst{};
            inst.model             = basePc.model;
            inst.normalMatrix      = basePc.normalMatrix;
            inst.worldBoundsSphere = Vec4{worldCenter.x, worldCenter.y, worldCenter.z, worldRadius};
            inst.meshIndex         = meshComp.meshAssetId - 1U;
            inst.materialId        = matId;
            inst.flags             = (isDoubleSided ? GpuCullInstanceFlags::DoubleSided : GpuCullInstanceFlags::None) |
                                     ((isUniformScale && !isOrthoCam) ? GpuCullInstanceFlags::UniformScale : GpuCullInstanceFlags::None);
            inst.prevLod           = prevLodForGpu;
            m_gpuCullInstancesScratch.push_back(inst);
            ++submittedMeshes;
            continue;
        }

        // Select discrete LOD (consistent between ZPrepass, ForwardPlusOpaque, and ShadowMapPass)
        u32       lodIndex = 0U;
        if (config.forcedLod >= 0) {
            lodIndex = std::min(static_cast<u32>(config.forcedLod), lodCount - 1U);
        } else if (config.enableLodSelection && lodCount > 1U) {
            const Vec3 localCenter{gpuMesh.boundingSphere.x, gpuMesh.boundingSphere.y, gpuMesh.boundingSphere.z};
            const Vec3 worldCenter = Vec3(world * Vec4(localCenter, 1.0f));
            const f32  worldRadius = gpuMesh.boundingSphere.w * maxScale;
            const f32  distance    = std::max(glm::length(worldCenter - cameraPos) - worldRadius, 0.05f);

            u32 prevLod = 0U;
            if (const auto it = m_entityLodCache.find(entKey); it != m_entityLodCache.end()) {
                prevLod = it->second.lod;
            }
            lodIndex = SelectMeshLodByProjectedError(gpuMesh.lodQueryProxy,
                                                     distance,
                                                     maxScale,
                                                     cameraFovY,
                                                     viewportHeight,
                                                     config.lodMaxPixelError,
                                                     prevLod,
                                                     config.lodHysteresis);
            lodIndex = std::min(lodIndex, lodCount - 1U);
            m_entityLodCache[entKey] = EntityLodCacheEntry{lodIndex, m_frameCounter};
        } else {
            m_entityLodCache[entKey] = EntityLodCacheEntry{0U, m_frameCounter};
        }

        const GpuMeshLodEntry& lod = gpuMesh.lods[static_cast<usize>(lodIndex)];

        // Shadow casters use the resolved LOD and are not frustum-culled by the camera
        if (sunCastsShadows && m_shadowPass.IsActive()) {
            ShadowDrawItem shadowItem{};
            shadowItem.vertexBuffer  = gpuMesh.vertexBuffer;
            shadowItem.indexBuffer   = gpuMesh.indexBuffer;
            shadowItem.indexCount    = lod.expandedIndexCount;
            shadowItem.firstIndex    = lod.expandedIndexOffset;
            shadowItem.useU16Indices = false;
            shadowItem.model         = world;
            shadowItem.doubleSided   = isDoubleSided;
            m_shadowItemsScratch.push_back(shadowItem);
        }

        if (config.enableFrustumCulling) {
            const AABB& boundsSrc = meshComp.localBounds.IsValid() ? meshComp.localBounds : gpuMesh.localBounds;
            if (boundsSrc.IsValid()) {
                const AABB worldBounds = boundsSrc.TransformBy(world);
                if (!frustum.IntersectsAABB(worldBounds)) {
                    ++culledMeshes;
                    continue;
                }
            }
        }

        ++submittedMeshes;
        if (lodIndex < kMaxMeshLodLevels) {
            ++lodEntityCounts[lodIndex];
        }

        const ObjectPushConstants basePc = BuildObjectPushConstants(world);
        const Mat3                world3 = Mat3(world);
        const bool canConeCull           = !isDoubleSided &&
                                           (det3 > 0.0f) &&
                                           (minScale > 1e-5f) &&
                                           ((maxScale / minScale) <= 1.05f);

        if (useMeshShaders) {
            totalMeshlets   += lod.globalMeshletCount;
            visibleMeshlets += lod.globalMeshletCount; // Meshlet culling runs on GPU in meshlet_opportunistic.task

            if (lod.globalMeshletCount > 0U) {
                const u32 objIndex = static_cast<u32>(m_meshObjectsScratch.size());
                GpuMeshShaderDrawObject obj{};
                obj.model                         = basePc.model;
                obj.normalMatrix                  = basePc.normalMatrix;
                obj.normalMatrix[3][3]            = maxScale;
                obj.materialId                    = matId;
                obj.lodLevel                      = lodIndex;
                obj.meshletOffset                 = lod.globalMeshletOffset;
                obj.meshletCount                  = lod.globalMeshletCount;
                obj.vertexBaseOffset              = gpuMesh.globalVertexBaseOffset;
                obj.meshletVertexBaseOffset       = gpuMesh.globalMeshletVertexBaseOffset;
                obj.meshletTriangleBaseByteOffset = gpuMesh.globalMeshletTriangleBaseByteOffset;
                obj.cullFlags                     = ((canConeCull && !isOrthoCam) ? 1U : 0U) |
                                                    (isDoubleSided ? 2U : 0U);
                m_meshObjectsScratch.push_back(obj);

                ForwardPlusMeshShaderDispatchItem disp{};
                disp.drawObjectIndex = objIndex;
                disp.meshletCount    = lod.globalMeshletCount;
                disp.doubleSided     = isDoubleSided;
                m_meshDispatchScratch.push_back(disp);
            }
            continue;
        }

        totalMeshlets += lod.meshletCount;

        auto isMeshletCulled = [&](const GpuMeshletEntry& me) noexcept -> bool {
            // 1. Frustum sphere test
            if (config.enableFrustumCulling && me.boundingSphere.w > 0.0f) {
                const Vec3 mWorldCenter = Vec3(world * Vec4(me.boundingSphere.x, me.boundingSphere.y, me.boundingSphere.z, 1.0f));
                const f32  mWorldRadius = me.boundingSphere.w * maxScale;
                if (!FrustumIntersectsSphere(frustum, mWorldCenter, mWorldRadius)) {
                    return true;
                }
            }

            // 2. Backface normal-cone culling (disabled for double-sided, non-uniform scale, mirrored, or degenerate cone)
            if (canConeCull && me.coneApexAndCutoff.w < 1.0f) {
                const Vec3 rawAxis = world3 * Vec3(me.coneAxisAndPad.x, me.coneAxisAndPad.y, me.coneAxisAndPad.z);
                const f32  axisLen = glm::length(rawAxis);
                if (axisLen > 1e-5f) {
                    const Vec3 worldAxis = rawAxis / axisLen;
                    if (isOrthoCam) {
                        if (glm::dot(cameraForward, worldAxis) >= me.coneApexAndCutoff.w) {
                            return true;
                        }
                    } else {
                        const Vec3 worldApex = Vec3(world * Vec4(me.coneApexAndCutoff.x, me.coneApexAndCutoff.y, me.coneApexAndCutoff.z, 1.0f));
                        const Vec3 toApex    = worldApex - cameraPos;
                        const f32  dist      = glm::length(toApex);
                        if (dist > 1e-5f && glm::dot(toApex, worldAxis) >= me.coneApexAndCutoff.w * dist) {
                            return true;
                        }
                    }
                }
            }

            return false;
        };

        if (perMeshletMode) {
            for (u32 m = 0U; m < lod.meshletCount; ++m) {
                const u32              mIdx = lod.meshletOffset + m;
                const GpuMeshletEntry& me   = gpuMesh.meshlets[static_cast<usize>(mIdx)];
                if (config.enableMeshletCulling && isMeshletCulled(me)) {
                    ++culledMeshlets;
                    continue;
                }
                ++visibleMeshlets;
                ForwardPlusBindlessDrawItem drawItem{};
                drawItem.pushConstants = PackObjectPushConstants(basePc.model, basePc.normalMatrix, matId, lodIndex, mIdx);
                drawItem.vertexBuffer  = gpuMesh.vertexBuffer;
                drawItem.indexBuffer   = gpuMesh.indexBuffer;
                drawItem.indexCount    = me.expandedIndexCount;
                drawItem.firstIndex    = me.expandedIndexOffset;
                drawItem.materialId    = matId;
                drawItem.useU16Indices = false;
                drawItem.doubleSided   = isDoubleSided;
                m_drawItemsScratch.push_back(drawItem);
            }
        } else if (!config.enableMeshletCulling) {
            visibleMeshlets += lod.meshletCount;
            ForwardPlusBindlessDrawItem drawItem{};
            drawItem.pushConstants = PackObjectPushConstants(basePc.model, basePc.normalMatrix, matId, lodIndex, lod.meshletOffset);
            drawItem.vertexBuffer  = gpuMesh.vertexBuffer;
            drawItem.indexBuffer   = gpuMesh.indexBuffer;
            drawItem.indexCount    = lod.expandedIndexCount;
            drawItem.firstIndex    = lod.expandedIndexOffset;
            drawItem.materialId    = matId;
            drawItem.useU16Indices = false;
            drawItem.doubleSided   = isDoubleSided;
            m_drawItemsScratch.push_back(drawItem);
        } else {
            // Coalesce contiguous visible meshlets into minimal DrawIndexed spans
            bool hasOpenRange = false;
            u32  rangeFirst   = 0U;
            u32  rangeCount   = 0U;
            u32  rangeFirstId = 0U;

            auto flushRange = [&]() {
                if (!hasOpenRange || rangeCount == 0U) {
                    return;
                }
                ForwardPlusBindlessDrawItem drawItem{};
                drawItem.pushConstants = PackObjectPushConstants(basePc.model, basePc.normalMatrix, matId, lodIndex, rangeFirstId);
                drawItem.vertexBuffer  = gpuMesh.vertexBuffer;
                drawItem.indexBuffer   = gpuMesh.indexBuffer;
                drawItem.indexCount    = rangeCount;
                drawItem.firstIndex    = rangeFirst;
                drawItem.materialId    = matId;
                drawItem.useU16Indices = false;
                drawItem.doubleSided   = isDoubleSided;
                m_drawItemsScratch.push_back(drawItem);
                hasOpenRange = false;
                rangeCount   = 0U;
            };

            for (u32 m = 0U; m < lod.meshletCount; ++m) {
                const u32              mIdx = lod.meshletOffset + m;
                const GpuMeshletEntry& me   = gpuMesh.meshlets[static_cast<usize>(mIdx)];
                if (isMeshletCulled(me)) {
                    ++culledMeshlets;
                    flushRange();
                    continue;
                }
                ++visibleMeshlets;
                if (hasOpenRange && (rangeFirst + rangeCount == me.expandedIndexOffset)) {
                    rangeCount += me.expandedIndexCount;
                } else {
                    flushRange();
                    hasOpenRange = true;
                    rangeFirst   = me.expandedIndexOffset;
                    rangeCount   = me.expandedIndexCount;
                    rangeFirstId = mIdx;
                }
            }
            flushRange();
        }
    }

    // Prune destroyed entities from LOD hysteresis cache when stale entries accumulate
    if (m_entityLodCache.size() > static_cast<usize>(visitedEntities) + 64U) {
        for (auto it = m_entityLodCache.begin(); it != m_entityLodCache.end(); ) {
            if (it->second.lastFrame != m_frameCounter) {
                it = m_entityLodCache.erase(it);
            } else {
                ++it;
            }
        }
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
    if (config.debugMode == ForwardPlusDebugMode::CsmCascades) {
        effectiveShadows.debugCascades = true;
    }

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

    bool hiZCullingActiveFrame  = false;
    bool hiZTwoPhaseActiveFrame = false;
    bool builtHiZThisFrame      = false;

    if (useGpuDriven) {
        if (!m_gpuCullInstancesScratch.empty() && !FlushGlobalGeometryPool()) {
            IX_LOG_ERROR("ForwardPlusRenderer", "FlushGlobalGeometryPool failed for GPU-driven path.");
            return false;
        }

        // Non-stalling readback of previously completed frame slot before overwriting it
        if (m_gpuDrivenSlotSubmitted[slot]) {
            GpuCullStats prevP1{};
            if (m_gpuCulling.ReadbackStats(slot, prevP1)) {
                if (m_gpuDrivenPhase2Submitted[slot]) {
                    GpuCullStats prevP2{};
                    if (m_gpuCulling.ReadbackPhase2Stats(slot, prevP2)) {
                        m_latestGpuCullStats = MergeGpuCullPhase2Stats(prevP1, prevP2);
                    } else {
                        m_latestGpuCullStats = prevP1;
                    }
                } else {
                    m_latestGpuCullStats = prevP1;
                }
            }
        }

        const bool hiZRequested = config.enableHiZCulling && SupportsHiZCulling() && !config.wireframe;
        // Disable destructive Hi-Z rebuild while culling camera is frozen so the frozen pyramid stays intact
        const bool buildHiZ     = hiZRequested && !m_cullCameraFrozen;

        const u32  prevHiZSlot  = m_cullCameraFrozen
                                      ? m_lastBuiltHiZSlot
                                      : ((slot + 1U) % kRgMaxFramesInFlight);
        const bool prevHiZValid = hiZRequested &&
                                  m_hasPrevCullMatrix &&
                                  (!m_cullCameraFrozen || m_hasBuiltHiZSlot) &&
                                  m_hiZPass.IsPyramidValid(prevHiZSlot);
        const bool wantTwoPhase = buildHiZ && config.enableTwoPhaseHiZ && prevHiZValid;

        hiZCullingActiveFrame = hiZRequested;
        builtHiZThisFrame     = buildHiZ;

        // Bind Hi-Z pyramid textures (always valid: fallback 1x1=1.0f when pyramid is invalid)
        RhiTextureHandle prevHiZPhys{};
        RhiTextureHandle currHiZPhys{};
        RhiSamplerHandle hiZSampler{};
        if (m_hiZPass.IsInitialized()) {
            prevHiZPhys = prevHiZValid ? m_hiZPass.GetPyramidTexture(prevHiZSlot) : m_hiZPass.GetFallbackTexture();
            currHiZPhys = buildHiZ ? m_hiZPass.GetPyramidTexture(slot) : m_hiZPass.GetFallbackTexture();
            hiZSampler  = m_hiZPass.GetSampler();
            if (!m_gpuCulling.UpdateHiZBindings(slot, prevHiZPhys, currHiZPhys, hiZSampler)) {
                IX_LOG_ERROR("ForwardPlusRenderer", "GpuCullingSystem::UpdateHiZBindings failed.");
                return false;
            }
        }

        RgTextureHandle prevHiZRg{};
        if (prevHiZValid) {
            RhiTextureDesc prevHiZDesc{};
            prevHiZDesc.width       = m_hiZPass.GetWidth();
            prevHiZDesc.height      = m_hiZPass.GetHeight();
            prevHiZDesc.mipLevels   = m_hiZPass.GetMipCount();
            prevHiZDesc.format      = RhiFormat::R32_FLOAT;
            prevHiZDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::Storage |
                                      RhiTextureUsage::TransferSrc | RhiTextureUsage::TransferDst;
            prevHiZDesc.debugName   = "PrevHiZPyramid";
            prevHiZDesc.type        = RhiTextureType::Texture2D;
            prevHiZDesc.arrayLayers = 1U;
            prevHiZRg = m_renderGraph->ImportTexture(
                "PrevHiZPyramid",
                m_hiZPass.GetPyramidTexture(prevHiZSlot),
                prevHiZDesc,
                RhiTextureLayout::ShaderReadOnly,
                RhiTextureLayout::ShaderReadOnly);
            if (!prevHiZRg.IsValid()) {
                IX_LOG_ERROR("ForwardPlusRenderer", "Failed to import PrevHiZPyramid into RenderGraph.");
                return false;
            }
        }

        const Mat4 currCullView = cullCamera.GetViewMatrix();
        const Mat4 currCullProj = cullCamera.GetProjectionMatrix();
        const Mat4 prevHiZView  = prevHiZValid ? m_hiZSlotView[prevHiZSlot] : currCullView;
        const Mat4 prevHiZProj  = prevHiZValid ? m_hiZSlotProj[prevHiZSlot] : currCullProj;

        GpuCullParams cullParams{};
        for (u32 p = 0U; p < 6U; ++p) {
            cullParams.frustumPlanes[p] = Vec4{
                frustum.planes[p].normal.x,
                frustum.planes[p].normal.y,
                frustum.planes[p].normal.z,
                frustum.planes[p].distance
            };
        }
        cullParams.cameraPosAndNear = Vec4{cameraPos.x, cameraPos.y, cameraPos.z, cullCamera.GetNearPlane()};
        const f32 safeFov    = std::clamp(cameraFovY, 1e-3f, 3.14059265f);
        const f32 tanHalfFov = std::tan(safeFov * 0.5f);
        const f32 projScale  = (tanHalfFov > 1e-6f) ? (1.0f / (2.0f * tanHalfFov)) : 1.0f;
        cullParams.lodParams = Vec4{
            std::max(viewportHeight, 1.0f),
            projScale,
            config.lodMaxPixelError,
            config.lodHysteresis
        };
        cullParams.instanceCount     = static_cast<u32>(m_gpuCullInstancesScratch.size());
        cullParams.maxDrawsPerBucket = m_gpuCulling.GetConfig().maxDrawsPerBucket;
        cullParams.forcedLod         = config.forcedLod;
        cullParams.flags             =
            (config.enableFrustumCulling ? GpuCullFlags::EnableFrustumCulling : GpuCullFlags::None) |
            (config.enableLodSelection ? GpuCullFlags::EnableLodSelection : GpuCullFlags::None) |
            (config.enableMeshletCulling
                 ? (GpuCullFlags::EnableMeshletCulling | GpuCullFlags::EnableConeCulling)
                 : GpuCullFlags::None) |
            (hiZRequested ? GpuCullFlags::EnableHiZCulling : GpuCullFlags::None) |
            (prevHiZValid ? GpuCullFlags::HiZHasPrevPyramid : GpuCullFlags::None);
        cullParams.hiZPrevView  = prevHiZView;
        cullParams.hiZPrevProj  = prevHiZProj;
        cullParams.hiZCurrView  = currCullView;
        cullParams.hiZCurrProj  = currCullProj;
        cullParams.hiZWidth     = m_hiZPass.IsInitialized() ? m_hiZPass.GetWidth() : 1U;
        cullParams.hiZHeight    = m_hiZPass.IsInitialized() ? m_hiZPass.GetHeight() : 1U;
        cullParams.hiZMipCount  = m_hiZPass.IsInitialized() ? m_hiZPass.GetMipCount() : 1U;
        cullParams.hiZDepthBias = 1e-5f;

        const bool useIndirectCount =
            m_device->GetGpuCapabilities().supportsDrawIndirectCount && !config.forceIndirectFallback;
        const bool clearIndirectForFallback = !useIndirectMeshShaders && !useIndirectCount;

        GpuCullPassHandles cullHandles{};
        if (!m_gpuCulling.AddToRenderGraph(*m_renderGraph,
                                           slot,
                                           cullParams,
                                           m_gpuCullInstancesScratch,
                                           clearIndirectForFallback,
                                           cullHandles,
                                           prevHiZRg)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "GpuCullingSystem::AddToRenderGraph failed.");
            return false;
        }

        GpuCullParams phase2Params = cullParams;
        phase2Params.flags        |= GpuCullFlags::HiZPhase2Disocclusion;

        RgTextureHandle     currHiZRg{};
        GpuDrivenHiZOptions hiZOpts{};
        hiZOpts.hiZPass               = m_hiZPass.IsInitialized() ? &m_hiZPass : nullptr;
        hiZOpts.gpuCulling            = &m_gpuCulling;
        hiZOpts.phase2CullParams      = &phase2Params;
        hiZOpts.phase2InstanceCount   = static_cast<u32>(m_gpuCullInstancesScratch.size());
        hiZOpts.prevHiZRg             = prevHiZRg;
        hiZOpts.buildHiZPyramid       = buildHiZ;
        hiZOpts.enableTwoPhase        = wantTwoPhase;
        hiZOpts.clearIndirectFallback = clearIndirectForFallback;
        hiZOpts.outCurrHiZRg          = &currHiZRg;
        hiZOpts.outPhase2Executed     = &hiZTwoPhaseActiveFrame;

        if (useIndirectMeshShaders) {
            const bool hasGeomReady = !m_gpuCullInstancesScratch.empty() && m_indirectMeshGeometryBound;
            if (!m_forwardPlusPass.AddGpuDrivenMeshShaderToRenderGraph(*m_renderGraph,
                                                                       slot,
                                                                       sceneUbo,
                                                                       clusterHandles,
                                                                       m_materials,
                                                                       cullHandles,
                                                                       hasGeomReady,
                                                                       rgHdr,
                                                                       rgDepth,
                                                                       config.enableDepthPrepass,
                                                                       config.wireframe,
                                                                       config.clearColor,
                                                                       &m_shadowPass,
                                                                       rgShadow,
                                                                       buildHiZ ? &hiZOpts : nullptr)) {
                IX_LOG_ERROR("ForwardPlusRenderer", "ForwardPlusPass::AddGpuDrivenMeshShaderToRenderGraph failed.");
                return false;
            }
        } else {
            if (!m_forwardPlusPass.AddGpuDrivenToRenderGraph(*m_renderGraph,
                                                             slot,
                                                             sceneUbo,
                                                             clusterHandles,
                                                             m_materials,
                                                             cullHandles,
                                                             m_globalVertexBuffer,
                                                             m_globalIndexBuffer,
                                                             rgHdr,
                                                             rgDepth,
                                                             config.enableDepthPrepass,
                                                             config.wireframe,
                                                             config.clearColor,
                                                             &m_shadowPass,
                                                             rgShadow,
                                                             buildHiZ ? &hiZOpts : nullptr)) {
                IX_LOG_ERROR("ForwardPlusRenderer", "ForwardPlusPass::AddGpuDrivenToRenderGraph failed.");
                return false;
            }
        }
    } else if (useMeshShaders) {
        ForwardPlusMeshShaderGeometryHandles geomHandles{};
        if (!m_meshObjectsScratch.empty()) {
            const u32 objCount = static_cast<u32>(m_meshObjectsScratch.size());
            if (!EnsureMeshShaderBuffersReady(slot, objCount)) {
                IX_LOG_ERROR("ForwardPlusRenderer", "Failed to prepare global/frame Mesh Shader geometry buffers.");
                return false;
            }

            GpuMeshShaderFrameHeader header{};
            for (u32 p = 0U; p < 6U; ++p) {
                header.frustumPlanes[p] = Vec4{
                    frustum.planes[p].normal.x,
                    frustum.planes[p].normal.y,
                    frustum.planes[p].normal.z,
                    frustum.planes[p].distance
                };
            }
            header.cameraPositionAndFlags = Vec4{cameraPos.x, cameraPos.y, cameraPos.z, 0.0f};
            header.enableFrustumCull      = config.enableFrustumCulling ? 1U : 0U;
            header.enableConeCull         = config.enableMeshletCulling ? 1U : 0U;
            header.objectCount            = objCount;
            header.pad0                   = 0U;

            const usize objectsBytes = static_cast<usize>(objCount) * sizeof(GpuMeshShaderDrawObject);
            const usize totalBytes   = sizeof(GpuMeshShaderFrameHeader) + objectsBytes;
            m_meshFrameUploadStaging.resize(totalBytes);
            std::memcpy(m_meshFrameUploadStaging.data(), &header, sizeof(GpuMeshShaderFrameHeader));
            std::memcpy(m_meshFrameUploadStaging.data() + sizeof(GpuMeshShaderFrameHeader),
                        m_meshObjectsScratch.data(),
                        objectsBytes);

            if (!m_device->UploadBufferData(m_meshFrameObjectBuffers[slot],
                                            m_meshFrameUploadStaging.data(),
                                            totalBytes,
                                            0U)) {
                IX_LOG_ERROR("ForwardPlusRenderer", "Failed to upload MeshShaderFrameAndObjectsSSBO.");
                return false;
            }

            const usize frameBufBytes = sizeof(GpuMeshShaderFrameHeader) +
                                        static_cast<usize>(m_meshFrameObjectCapacities[slot]) * sizeof(GpuMeshShaderDrawObject);
            geomHandles.frameObjects = m_renderGraph->ImportBuffer(
                "MeshShaderFrameObjects",
                m_meshFrameObjectBuffers[slot],
                RhiBufferDesc{frameBufBytes, RhiBufferUsage::Storage, RhiMemoryUsage::CpuToGpu, "MeshShaderFrameObjects"},
                RhiPipelineStageFlags::Host,
                RhiAccessFlags::HostWrite);
            geomHandles.globalVertices = m_renderGraph->ImportBuffer(
                "GlobalMeshVertices",
                m_globalVertexBuffer,
                RhiBufferDesc{m_globalVertexBufferBytes,
                              RhiBufferUsage::Vertex | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
                              RhiMemoryUsage::GpuOnly,
                              "GlobalMeshVertices"},
                RhiPipelineStageFlags::Transfer,
                RhiAccessFlags::TransferWrite);
            geomHandles.globalMeshlets = m_renderGraph->ImportBuffer(
                "GlobalMeshlets",
                m_globalMeshletBuffer,
                RhiBufferDesc{m_globalMeshletBufferBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "GlobalMeshlets"},
                RhiPipelineStageFlags::Transfer,
                RhiAccessFlags::TransferWrite);
            geomHandles.globalMeshletVertices = m_renderGraph->ImportBuffer(
                "GlobalMeshletVertices",
                m_globalMeshletVertexBuffer,
                RhiBufferDesc{m_globalMeshletVertexBufferBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "GlobalMeshletVertices"},
                RhiPipelineStageFlags::Transfer,
                RhiAccessFlags::TransferWrite);
            geomHandles.globalMeshletTriangles = m_renderGraph->ImportBuffer(
                "GlobalMeshletTriangles",
                m_globalMeshletTriangleBuffer,
                RhiBufferDesc{m_globalMeshletTriangleBufferBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "GlobalMeshletTriangles"},
                RhiPipelineStageFlags::Transfer,
                RhiAccessFlags::TransferWrite);
        }

        if (!m_forwardPlusPass.AddMeshShaderToRenderGraph(*m_renderGraph,
                                                          slot,
                                                          sceneUbo,
                                                          clusterHandles,
                                                          m_materials,
                                                          geomHandles,
                                                          rgHdr,
                                                          rgDepth,
                                                          m_meshDispatchScratch,
                                                          config.enableDepthPrepass,
                                                          config.clearColor,
                                                          &m_shadowPass,
                                                          rgShadow,
                                                          config.wireframe)) {
            IX_LOG_ERROR("ForwardPlusRenderer", "ForwardPlusPass::AddMeshShaderToRenderGraph failed.");
            return false;
        }
    } else {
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

    if (useGpuDriven) {
        m_gpuDrivenSlotSubmitted[slot]   = true;
        m_gpuDrivenPhase2Submitted[slot] = hiZTwoPhaseActiveFrame;
        m_lastGpuDrivenSlot              = slot;
        m_hasGpuDrivenFrameSubmitted     = true;

        if (builtHiZThisFrame) {
            const Mat4 builtView = cullCamera.GetViewMatrix();
            const Mat4 builtProj = cullCamera.GetProjectionMatrix();
            m_hiZSlotView[slot]  = builtView;
            m_hiZSlotProj[slot]  = builtProj;
            m_prevCullView       = builtView;
            m_prevCullProj       = builtProj;
            m_hasPrevCullMatrix  = true;
            m_lastBuiltHiZSlot   = slot;
            m_hasBuiltHiZSlot    = true;
        }
    }

    const RgCompiledStats& rgStats = m_renderGraph->GetCompiledStats();
    FrameCpuStats&         cpu     = m_frameCpuStats[slot];
    cpu.submittedMeshes            = submittedMeshes;
    cpu.culledMeshes               = culledMeshes;
    cpu.shadowCasters              = static_cast<u32>(m_shadowItemsScratch.size());
    cpu.activeLocalLights          = activeLocalLights;
    cpu.executedGraphPasses        = rgStats.executedPasses;
    cpu.culledGraphPasses          = rgStats.culledPasses;
    cpu.totalMeshlets              = totalMeshlets;
    cpu.visibleMeshlets            = visibleMeshlets;
    cpu.culledMeshlets             = culledMeshlets;
    cpu.submittedMeshletDraws      = (useMeshShaders || useGpuDriven) ? 0U : static_cast<u32>(m_drawItemsScratch.size());
    cpu.meshShaderPathActive               = useMeshShaders;
    cpu.submittedMeshTaskDispatches        = useMeshShaders ? static_cast<u32>(m_meshDispatchScratch.size()) : 0U;
    cpu.gpuDrivenPathActive                = useGpuDriven;
    cpu.submittedIndirectDraws             = (useGpuDrivenVertex && !m_gpuCullInstancesScratch.empty())
                                                 ? (hiZTwoPhaseActiveFrame ? 4U : 2U)
                                                 : 0U;
    cpu.indirectMeshShaderPathActive       = useIndirectMeshShaders;
    cpu.submittedIndirectMeshTaskDispatches = (useIndirectMeshShaders && !m_gpuCullInstancesScratch.empty())
                                                 ? (hiZTwoPhaseActiveFrame ? 4U : 2U)
                                                 : 0U;
    cpu.hiZCullingActive                   = hiZCullingActiveFrame;
    cpu.hiZTwoPhaseActive          = hiZTwoPhaseActiveFrame;
    cpu.cullingCameraFrozen        = m_cullCameraFrozen;
    cpu.hiZCulledMeshlets          = useGpuDriven ? m_latestGpuCullStats.hiZCulledMeshletCount : 0U;
    cpu.hiZDisoccludedMeshlets     = useGpuDriven ? m_latestGpuCullStats.hiZDisoccludedMeshletCount : 0U;
    cpu.gpuCullStats               = useGpuDriven ? m_latestGpuCullStats : GpuCullStats{};
    cpu.lodEntityCounts            = lodEntityCounts;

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

    outMetrics.submittedMeshes             = cpu.submittedMeshes;
    outMetrics.culledMeshes                = cpu.culledMeshes;
    outMetrics.shadowCasters               = cpu.shadowCasters;
    outMetrics.activeLocalLights           = cpu.activeLocalLights;
    outMetrics.executedGraphPasses         = cpu.executedGraphPasses;
    outMetrics.culledGraphPasses           = cpu.culledGraphPasses;
    outMetrics.totalMeshlets               = cpu.totalMeshlets;
    outMetrics.visibleMeshlets             = cpu.visibleMeshlets;
    outMetrics.culledMeshlets              = cpu.culledMeshlets;
    outMetrics.submittedMeshletDraws       = cpu.submittedMeshletDraws;
    outMetrics.meshShaderPathActive                = cpu.meshShaderPathActive;
    outMetrics.submittedMeshTaskDispatches         = cpu.submittedMeshTaskDispatches;
    outMetrics.gpuDrivenPathActive                 = cpu.gpuDrivenPathActive;
    outMetrics.submittedIndirectDraws              = cpu.submittedIndirectDraws;
    outMetrics.indirectMeshShaderPathActive        = cpu.indirectMeshShaderPathActive;
    outMetrics.submittedIndirectMeshTaskDispatches = cpu.submittedIndirectMeshTaskDispatches;
    outMetrics.hiZCullingActive                    = cpu.hiZCullingActive;
    outMetrics.hiZTwoPhaseActive           = cpu.hiZTwoPhaseActive;
    outMetrics.cullingCameraFrozen         = cpu.cullingCameraFrozen;
    outMetrics.hiZCulledMeshlets           = cpu.hiZCulledMeshlets;
    outMetrics.hiZDisoccludedMeshlets      = cpu.hiZDisoccludedMeshlets;
    outMetrics.gpuCullStats                = cpu.gpuCullStats;
    if (cpu.gpuDrivenPathActive && SupportsGpuDrivenPath()) {
        GpuCullStats liveStats{};
        if (m_gpuCulling.ReadbackStats(slot, liveStats)) {
            if (cpu.hiZTwoPhaseActive) {
                GpuCullStats phase2Stats{};
                if (m_gpuCulling.ReadbackPhase2Stats(slot, phase2Stats)) {
                    liveStats = MergeGpuCullPhase2Stats(liveStats, phase2Stats);
                }
            }
            outMetrics.gpuCullStats           = liveStats;
            outMetrics.hiZCulledMeshlets      = liveStats.hiZCulledMeshletCount;
            outMetrics.hiZDisoccludedMeshlets = liveStats.hiZDisoccludedMeshletCount;
        }
    }
    outMetrics.lodEntityCounts             = cpu.lodEntityCounts;
    outMetrics.totalGpuTimeMs              = 0.0;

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
