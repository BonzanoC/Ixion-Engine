#include <ixion/render/ShadowMapPass.h>

#include <ixion/core/Log.h>
#include <ixion/core/MathUtils.h>
#include <ixion/rhi/IRhiCommandList.h>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ixion {

namespace {

constexpr std::array<const char*, kMaxShadowCascades> kCascadePassNames{
    "ShadowCascade0",
    "ShadowCascade1",
    "ShadowCascade2",
    "ShadowCascade3"
};

bool TransitionDepthArrayToReadOnly(IRhiDevice& device, RhiTextureHandle texture) noexcept {
    IRhiCommandList* cmd = device.BeginCommandList();
    if (cmd == nullptr) {
        return false;
    }
    const RhiTextureBarrier barrier{
        texture,
        RhiTextureLayout::Undefined,
        RhiTextureLayout::DepthStencilReadOnly,
        RhiPipelineStageFlags::TopOfPipe,
        RhiAccessFlags::None,
        RhiPipelineStageFlags::FragmentShader,
        RhiAccessFlags::ShaderRead,
        RhiTextureSubresourceRange{0U, kAllSubresources, 0U, kAllSubresources}
    };
    const bool ok = cmd->TextureBarrier(std::span<const RhiTextureBarrier>(&barrier, 1U)) &&
                    cmd->End() &&
                    device.SubmitCommandList(cmd, nullptr, 0U);
    if (ok) {
        device.WaitIdle();
    }
    return ok;
}

} // namespace

void ComputeCascadedShadowSplits(f32 zNear,
                                 f32 zFar,
                                 f32 maxShadowDistance,
                                 u32 cascadeCount,
                                 f32 lambda,
                                 std::array<f32, kMaxShadowCascades>& outSplits) noexcept {
    outSplits.fill(0.0f);

    if (!std::isfinite(zNear) || !std::isfinite(zFar) || zNear <= 0.0f || zFar <= zNear || cascadeCount == 0U) {
        return;
    }

    const u32 count = std::min(cascadeCount, kMaxShadowCascades);
    const f32 safeMaxDist = (std::isfinite(maxShadowDistance) && maxShadowDistance > zNear)
                                ? maxShadowDistance
                                : zFar;
    const f32 effectiveFar = std::min(zFar, safeMaxDist);
    const f32 clampedLambda = std::isfinite(lambda) ? std::clamp(lambda, 0.0f, 1.0f) : 0.65f;
    const f32 ratio = effectiveFar / zNear;

    f32 prev = zNear;
    for (u32 i = 0U; i < count; ++i) {
        const f32 t    = static_cast<f32>(i + 1U) / static_cast<f32>(count);
        const f32 cLog = zNear * std::pow(ratio, t);
        const f32 cUni = zNear + (effectiveFar - zNear) * t;
        f32 split      = cUni * (1.0f - clampedLambda) + cLog * clampedLambda;
        if (i + 1U == count) {
            split = effectiveFar;
        }
        split = std::clamp(split, prev + 1e-4f, effectiveFar);
        outSplits[i] = split;
        prev         = split;
    }
    for (u32 i = count; i < kMaxShadowCascades; ++i) {
        outSplits[i] = effectiveFar;
    }
}

GpuShadowData BuildCascadedShadowData(const Camera& camera,
                                      const Vec3& sunDirection,
                                      u32 resolution,
                                      u32 cascadeCount,
                                      const ShadowSettings& settings) noexcept {
    GpuShadowData out{};
    for (Mat4& m : out.lightViewProj) {
        m = Mat4(1.0f);
    }

    const u32 count = std::min(cascadeCount, kMaxShadowCascades);
    if (count == 0U || resolution == 0U || !settings.enabled) {
        out.cascadeCount  = 0U;
        out.enabled       = 0U;
        out.debugCascades = 0U;
        return out;
    }

    Vec3 sunDir{0.0f, 1.0f, 0.0f};
    if (std::isfinite(sunDirection.x) && std::isfinite(sunDirection.y) && std::isfinite(sunDirection.z)) {
        const f32 len = glm::length(sunDirection);
        if (std::isfinite(len) && len > kEpsilon) {
            sunDir = sunDirection / len;
        }
    }

    const f32 zNear = camera.GetNearPlane();
    const f32 zFar  = camera.GetFarPlane();
    std::array<f32, kMaxShadowCascades> splits{};
    ComputeCascadedShadowSplits(zNear, zFar, settings.maxShadowDistance, count, settings.splitLambda, splits);

    const Vec3 camPos     = camera.GetPosition();
    const Vec3 camForward = camera.GetForward();
    const Vec3 camRight   = camera.GetRight();
    const Vec3 camUp      = camera.GetUp();
    const f32  aspect     = camera.GetAspectRatio();
    const bool isOrtho    = (camera.GetProjection() == CameraProjection::Orthographic);
    const f32  tanHalfFov = std::tan(camera.GetFovYRadians() * 0.5f);
    const f32  orthoHalfH = camera.GetOrthoSize();

    const Vec3 lightUp = (std::fabs(glm::dot(sunDir, kWorldUp)) > 0.99f)
                             ? Vec3{0.0f, 0.0f, 1.0f}
                             : kWorldUp;
    // Origin-anchored light basis for translation-invariant texel snapping
    const Mat4 lightBasisView    = math::LookAt(sunDir, Vec3{0.0f, 0.0f, 0.0f}, lightUp);
    const Mat4 invLightBasisView = glm::inverse(lightBasisView);

    const f32 safeZPadding = (std::isfinite(settings.zPadding) && settings.zPadding >= 0.0f)
                                 ? settings.zPadding
                                 : 40.0f;

    f32 prevSplit = zNear;
    for (u32 c = 0U; c < count; ++c) {
        const f32 currSplit = splits[c];

        const f32 hNear = isOrtho ? orthoHalfH : (prevSplit * tanHalfFov);
        const f32 wNear = hNear * aspect;
        const f32 hFar  = isOrtho ? orthoHalfH : (currSplit * tanHalfFov);
        const f32 wFar  = hFar * aspect;

        const Vec3 nc = camPos + camForward * prevSplit;
        const Vec3 fc = camPos + camForward * currSplit;

        const std::array<Vec3, 8> corners{{
            nc - camRight * wNear - camUp * hNear,
            nc + camRight * wNear - camUp * hNear,
            nc + camRight * wNear + camUp * hNear,
            nc - camRight * wNear + camUp * hNear,
            fc - camRight * wFar - camUp * hFar,
            fc + camRight * wFar - camUp * hFar,
            fc + camRight * wFar + camUp * hFar,
            fc - camRight * wFar + camUp * hFar
        }};

        Vec3 center{0.0f, 0.0f, 0.0f};
        for (const Vec3& p : corners) {
            center += p;
        }
        center *= (1.0f / 8.0f);

        f32 radius = 0.0f;
        for (const Vec3& p : corners) {
            radius = std::max(radius, glm::length(p - center));
        }
        // Quantize radius slightly so floating-point rotation noise does not change texel size
        radius = std::max(std::ceil(radius * 16.0f) / 16.0f, 0.5f);

        // Snap bounding sphere center to light-space texel grid to eliminate shadow shimmering
        const f32  worldUnitsPerTexel = (2.0f * radius) / static_cast<f32>(resolution);
        Vec3       centerLS           = Vec3(lightBasisView * Vec4(center, 1.0f));
        centerLS.x                    = std::floor(centerLS.x / worldUnitsPerTexel) * worldUnitsPerTexel;
        centerLS.y                    = std::floor(centerLS.y / worldUnitsPerTexel) * worldUnitsPerTexel;
        const Vec3 snappedCenter      = Vec3(invLightBasisView * Vec4(centerLS, 1.0f));

        const f32  eyeDist    = radius + safeZPadding;
        const Vec3 lightEye   = snappedCenter + sunDir * eyeDist;
        const Mat4 lightView  = math::LookAt(lightEye, snappedCenter, lightUp);
        const f32  zNearLight = 0.1f;
        const f32  zFarLight  = std::max(2.0f * radius + safeZPadding, zNearLight + 1.0f);
        const Mat4 lightProj  = math::OrthographicVulkan(-radius, radius, -radius, radius, zNearLight, zFarLight);

        out.lightViewProj[c] = lightProj * lightView;
        prevSplit            = currSplit;
    }

    const f32 safeNormalBias = (std::isfinite(settings.normalBias) && settings.normalBias >= 0.0f)
                                   ? settings.normalBias
                                   : 0.015f;
    const f32 safeStrength = std::isfinite(settings.shadowStrength)
                                 ? std::clamp(settings.shadowStrength, 0.0f, 1.0f)
                                 : 1.0f;

    out.cascadeSplits = Vec4{splits[0], splits[1], splits[2], splits[3]};
    out.shadowParams  = Vec4{
        safeNormalBias,
        1.0f / static_cast<f32>(resolution),
        safeStrength,
        splits[count - 1U]
    };
    out.cascadeCount  = count;
    out.enabled       = 1U;
    out.debugCascades = settings.debugCascades ? 1U : 0U;
    out.padding       = 0U;
    return out;
}

ShadowMapPass::~ShadowMapPass() {
    Shutdown();
}

bool ShadowMapPass::Initialize(IRhiDevice& device,
                               const TierPolicy& policy,
                               std::span<const u32> shadowVertSpirv) noexcept {
    if (!policy.enableShadows || policy.shadowCascadeCount == 0U || policy.shadowMapResolution == 0U) {
        return Initialize(device, 0U, 0U, shadowVertSpirv);
    }
    return Initialize(device, policy.shadowMapResolution, policy.shadowCascadeCount, shadowVertSpirv);
}

bool ShadowMapPass::Initialize(IRhiDevice& device,
                               u32 resolution,
                               u32 cascadeCount,
                               std::span<const u32> shadowVertSpirv) noexcept {
    if (m_initialized) {
        Shutdown();
    }

    m_device = &device;

    const bool active = (resolution > 0U) && (cascadeCount > 0U);
    if (active && (cascadeCount > kMaxShadowCascades || shadowVertSpirv.empty())) {
        IX_LOG_ERROR("ShadowMapPass", "Initialize rejected invalid cascadeCount (%u) or empty SPIR-V.", cascadeCount);
        Shutdown();
        return false;
    }

    m_active       = active;
    m_resolution   = active ? resolution : 1U;
    m_cascadeCount = active ? cascadeCount : 0U;

    // Create Set 3 layout (binding 0 = ShadowUBO, binding 1 = sampler2DArrayShadow)
    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 2U;
    layoutDesc.debugName    = "CsmShadowSetLayout";
    layoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    layoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Fragment};
    m_shadowSetLayout = device.CreateDescriptorSetLayout(layoutDesc);

    RhiSamplerDesc samplerDesc{};
    samplerDesc.minFilter     = RhiFilterMode::Linear;
    samplerDesc.magFilter     = RhiFilterMode::Linear;
    samplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    samplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    samplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    samplerDesc.maxAnisotropy = 0.0f;
    samplerDesc.compareEnable = true;
    samplerDesc.compareOp     = RhiCompareOp::LessOrEqual;
    samplerDesc.debugName     = "CsmShadowCompareSampler";
    m_shadowCompareSampler = device.CreateSampler(samplerDesc);

    RhiTextureDesc texDesc{};
    texDesc.width       = m_resolution;
    texDesc.height      = m_resolution;
    texDesc.mipLevels   = 1U;
    texDesc.format      = RhiFormat::D32_FLOAT;
    texDesc.usage       = RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled;
    texDesc.debugName   = active ? "CsmShadowMapArray" : "CsmDummyShadowMapArray";
    texDesc.type        = RhiTextureType::Texture2DArray;
    texDesc.arrayLayers = active ? m_cascadeCount : 1U;
    m_shadowMapArray    = device.CreateTexture(texDesc);

    if (!m_shadowSetLayout.IsValid() || !m_shadowCompareSampler.IsValid() || !m_shadowMapArray.IsValid()) {
        IX_LOG_ERROR("ShadowMapPass", "Failed to create CSM shadow map layout/sampler/texture.");
        Shutdown();
        return false;
    }

    if (!TransitionDepthArrayToReadOnly(device, m_shadowMapArray)) {
        IX_LOG_ERROR("ShadowMapPass", "Failed to transition initial CSM shadow map layout.");
        Shutdown();
        return false;
    }

    const GpuShadowData disabledData{};
    for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
        m_shadowUbo[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(GpuShadowData),
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "CsmShadowUBO"
        });
        m_shadowSets[f] = device.CreateDescriptorSet(m_shadowSetLayout);
        m_frameDrawItems[f].reserve(256U);

        if (!m_shadowUbo[f].IsValid() || !m_shadowSets[f].IsValid() ||
            !device.UploadBufferData(m_shadowUbo[f], &disabledData, sizeof(disabledData), 0U)) {
            IX_LOG_ERROR("ShadowMapPass", "Failed to create/initialize per-frame CSM UBO/DescriptorSet.");
            Shutdown();
            return false;
        }

        RhiDescriptorWrite wUbo{};
        wUbo.set     = m_shadowSets[f];
        wUbo.binding = 0U;
        wUbo.type    = RhiDescriptorType::UniformBuffer;
        wUbo.buffer  = m_shadowUbo[f];

        RhiDescriptorWrite wMap{};
        wMap.set             = m_shadowSets[f];
        wMap.binding         = 1U;
        wMap.type            = RhiDescriptorType::CombinedImageSampler;
        wMap.texture         = m_shadowMapArray;
        wMap.sampler         = m_shadowCompareSampler;
        wMap.mipLevel        = 0U;
        wMap.baseArrayLayer  = 0U;
        wMap.arrayLayerCount = kAllSubresources;

        if (!device.UpdateDescriptorSet(wUbo) || !device.UpdateDescriptorSet(wMap)) {
            IX_LOG_ERROR("ShadowMapPass", "Failed to bind CSM descriptor set.");
            Shutdown();
            return false;
        }
    }

    if (active) {
        m_shadowVertShader = device.CreateShader(RhiShaderDesc{
            RhiShaderStage::Vertex, shadowVertSpirv, "main", "CsmShadowDepthVS"
        });
        if (!m_shadowVertShader.IsValid()) {
            IX_LOG_ERROR("ShadowMapPass", "Failed to create CSM shadow vertex shader.");
            Shutdown();
            return false;
        }

        const RhiVertexBinding   vb{0U, static_cast<u32>(sizeof(Vertex3D)), false};
        const RhiVertexAttribute posAttr{0U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))};
        const RhiPushConstantRange pushRange{
            RhiShaderStageFlags::Vertex, 0U, static_cast<u32>(sizeof(ShadowDrawPushConstants))
        };

        RhiGraphicsPipelineDesc pipeDesc{};
        pipeDesc.vertexShader       = m_shadowVertShader;
        pipeDesc.vertexBindings     = std::span<const RhiVertexBinding>(&vb, 1U);
        pipeDesc.vertexAttributes   = std::span<const RhiVertexAttribute>(&posAttr, 1U);
        pipeDesc.pushConstantRanges = std::span<const RhiPushConstantRange>(&pushRange, 1U);
        pipeDesc.cullMode           = RhiCullMode::Back;
        pipeDesc.frontFace          = RhiFrontFace::CounterClockwise;
        pipeDesc.colorFormat        = RhiFormat::Unknown;
        pipeDesc.depthFormat        = RhiFormat::D32_FLOAT;
        pipeDesc.depthTestEnable    = true;
        pipeDesc.depthWriteEnable   = true;
        pipeDesc.depthCompareOp     = RhiCompareOp::Less;
        pipeDesc.depthBiasEnable    = true;
        pipeDesc.debugName          = "CsmShadowBackCullPipeline";
        m_pipelineBackCull = device.CreateGraphicsPipeline(pipeDesc);

        pipeDesc.cullMode  = RhiCullMode::None;
        pipeDesc.debugName = "CsmShadowDoubleSidedPipeline";
        m_pipelineDoubleSided = device.CreateGraphicsPipeline(pipeDesc);

        if (!m_pipelineBackCull.IsValid() || !m_pipelineDoubleSided.IsValid()) {
            IX_LOG_ERROR("ShadowMapPass", "Failed to create CSM shadow graphics pipelines.");
            Shutdown();
            return false;
        }
    }

    if (!m_lastShadowData) {
        m_lastShadowData = std::make_unique<GpuShadowData>(disabledData);
    } else {
        *m_lastShadowData = disabledData;
    }
    m_initialized    = true;
    return true;
}

void ShadowMapPass::Shutdown() noexcept {
    if (m_device != nullptr) {
        for (u32 f = 0U; f < kRgMaxFramesInFlight; ++f) {
            if (m_shadowSets[f].IsValid()) {
                m_device->DestroyDescriptorSet(m_shadowSets[f]);
                m_shadowSets[f] = {};
            }
            if (m_shadowUbo[f].IsValid()) {
                m_device->DestroyBuffer(m_shadowUbo[f]);
                m_shadowUbo[f] = {};
            }
            m_frameDrawItems[f].clear();
        }
        if (m_pipelineDoubleSided.IsValid()) {
            m_device->DestroyPipeline(m_pipelineDoubleSided);
            m_pipelineDoubleSided = {};
        }
        if (m_pipelineBackCull.IsValid()) {
            m_device->DestroyPipeline(m_pipelineBackCull);
            m_pipelineBackCull = {};
        }
        if (m_shadowMapArray.IsValid()) {
            m_device->DestroyTexture(m_shadowMapArray);
            m_shadowMapArray = {};
        }
        if (m_shadowCompareSampler.IsValid()) {
            m_device->DestroySampler(m_shadowCompareSampler);
            m_shadowCompareSampler = {};
        }
        if (m_shadowSetLayout.IsValid()) {
            m_device->DestroyDescriptorSetLayout(m_shadowSetLayout);
            m_shadowSetLayout = {};
        }
        if (m_shadowVertShader.IsValid()) {
            m_device->DestroyShader(m_shadowVertShader);
            m_shadowVertShader = {};
        }
    }

    m_device       = nullptr;
    m_initialized  = false;
    m_active       = false;
    m_resolution   = 0U;
    m_cascadeCount = 0U;
    m_lastShadowData.reset();
}

bool ShadowMapPass::AddToRenderGraph(RenderGraph& graph,
                                     u32 frameIndex,
                                     const Camera& camera,
                                     const Vec3& sunDirection,
                                     const ShadowSettings& settings,
                                     std::span<const ShadowDrawItem> drawItems,
                                     RgTextureHandle& outShadowMapHandle) noexcept {
    outShadowMapHandle = {};
    if (!m_initialized || m_device == nullptr) {
        return false;
    }

    const u32  slot       = frameIndex % kRgMaxFramesInFlight;
    const bool runShadows = m_active && settings.enabled && (m_cascadeCount > 0U);

    *m_lastShadowData = runShadows
                            ? BuildCascadedShadowData(camera, sunDirection, m_resolution, m_cascadeCount, settings)
                            : GpuShadowData{};

    if (!m_device->UploadBufferData(m_shadowUbo[slot], m_lastShadowData.get(), sizeof(GpuShadowData), 0U)) {
        IX_LOG_ERROR("ShadowMapPass", "Failed to upload GpuShadowData.");
        return false;
    }

    RhiTextureDesc importDesc{};
    importDesc.width       = m_resolution;
    importDesc.height      = m_resolution;
    importDesc.mipLevels   = 1U;
    importDesc.format      = RhiFormat::D32_FLOAT;
    importDesc.usage       = RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled;
    importDesc.debugName   = "CsmShadowMapArray";
    importDesc.type        = RhiTextureType::Texture2DArray;
    importDesc.arrayLayers = m_active ? m_cascadeCount : 1U;

    // When active, cascades clear every layer from Undefined; when inactive, the texture stays in DepthStencilReadOnly.
    const RhiTextureLayout initLayout = runShadows
                                            ? RhiTextureLayout::Undefined
                                            : RhiTextureLayout::DepthStencilReadOnly;

    outShadowMapHandle = graph.ImportTexture("CsmShadowMapArray",
                                             m_shadowMapArray,
                                             importDesc,
                                             initLayout,
                                             RhiTextureLayout::DepthStencilReadOnly);
    if (!outShadowMapHandle.IsValid()) {
        return false;
    }

    if (!runShadows) {
        return true;
    }

    std::vector<ShadowDrawItem>& cachedItems = m_frameDrawItems[slot];
    cachedItems.assign(drawItems.begin(), drawItems.end());
    const ShadowDrawItem* itemsPtr   = cachedItems.empty() ? nullptr : cachedItems.data();
    const usize           itemsCount = cachedItems.size();

    for (u32 c = 0U; c < m_cascadeCount; ++c) {
        struct CascadePassData {
            RhiPipelineHandle     pipeBack;
            RhiPipelineHandle     pipeDoubleSided;
            Mat4                  lightViewProj;
            f32                   biasConstant;
            f32                   biasSlope;
            const ShadowDrawItem* items;
            usize                 itemCount;
        };

        const bool added = graph.AddPass<CascadePassData>(
            kCascadePassNames[c],
            RgPassType::Graphics,
            [&](RgPassBuilder& b, CascadePassData& d) {
                d.pipeBack        = m_pipelineBackCull;
                d.pipeDoubleSided = m_pipelineDoubleSided;
                d.lightViewProj   = m_lastShadowData->lightViewProj[c];
                d.biasConstant    = settings.depthBiasConstant;
                d.biasSlope       = settings.depthBiasSlope;
                d.items           = itemsPtr;
                d.itemCount       = itemsCount;

                const RhiTextureSubresourceRange layerSub{0U, 1U, c, 1U};
                b.WriteTexture(outShadowMapHandle, RgTextureUsage::DepthAttachment, layerSub,
                               RhiLoadOp::Clear, {}, 1.0f);
            },
            [](const CascadePassData& d, const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                cmd.SetDepthBias(d.biasConstant, 0.0f, d.biasSlope);

                RhiPipelineHandle boundPipe{};
                for (usize i = 0U; i < d.itemCount; ++i) {
                    const ShadowDrawItem& item = d.items[i];
                    if (!item.vertexBuffer.IsValid() || !item.indexBuffer.IsValid() || item.indexCount == 0U) {
                        continue;
                    }
                    const RhiPipelineHandle targetPipe = item.doubleSided ? d.pipeDoubleSided : d.pipeBack;
                    if (!(boundPipe == targetPipe)) {
                        cmd.BindPipeline(targetPipe);
                        boundPipe = targetPipe;
                    }
                    const ShadowDrawPushConstants pc{d.lightViewProj, item.model};
                    cmd.PushConstants(targetPipe,
                                      RhiShaderStageFlags::Vertex,
                                      0U,
                                      static_cast<u32>(sizeof(ShadowDrawPushConstants)),
                                      &pc);
                    cmd.BindVertexBuffer(0U, item.vertexBuffer, 0U);
                    cmd.BindIndexBuffer(item.indexBuffer, 0U, item.useU16Indices);
                    cmd.DrawIndexed(item.indexCount, 1U, item.firstIndex, 0, 0U);
                }
            });

        if (!added) {
            return false;
        }
    }

    return true;
}

} // namespace ixion
