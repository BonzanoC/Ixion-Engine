#include <ixion/render/IblBuilder.h>

#include <ixion/core/Log.h>
#include <ixion/rhi/IRhiCommandList.h>

#include <array>
#include <vector>

namespace ixion {

namespace {

constexpr bool IsPowerOfTwo(u32 v) noexcept {
    return v != 0U && ((v & (v - 1U)) == 0U);
}

constexpr u32 MaxMipLevels(u32 dim) noexcept {
    u32 mips = 1U;
    while (dim > 1U) {
        dim >>= 1U;
        ++mips;
    }
    return mips;
}

constexpr u32 MipDim(u32 dim, u32 mip) noexcept {
    const u32 shifted = (mip < 32U) ? (dim >> mip) : 1U;
    return shifted > 0U ? shifted : 1U;
}

struct BrdfPushConstants {
    u32 width  = 0U;
    u32 height = 0U;
};

struct CubeFacePushConstants {
    u32 faceSize = 0U;
    u32 pad      = 0U;
};

struct PrefilterPushConstants {
    u32 mipSize     = 0U;
    f32 roughness   = 0.0f;
    u32 sampleCount = 128U;
    u32 pad         = 0U;
};

} // namespace

void IblResources::Destroy(IRhiDevice& device) noexcept {
    if (lutSampler.IsValid()) {
        device.DestroySampler(lutSampler);
        lutSampler = {};
    }
    if (cubeSampler.IsValid()) {
        device.DestroySampler(cubeSampler);
        cubeSampler = {};
    }
    if (prefilteredEnvMap.IsValid()) {
        device.DestroyTexture(prefilteredEnvMap);
        prefilteredEnvMap = {};
    }
    if (irradianceMap.IsValid()) {
        device.DestroyTexture(irradianceMap);
        irradianceMap = {};
    }
    if (envCubemap.IsValid()) {
        device.DestroyTexture(envCubemap);
        envCubemap = {};
    }
    if (brdfLut.IsValid()) {
        device.DestroyTexture(brdfLut);
        brdfLut = {};
    }
    prefilterMipLevels = 0U;
}

bool IblBuilder::BuildFromHdrImage(IRhiDevice& device,
                                   const HdrImageData& hdrImage,
                                   const IblBuildDesc& desc,
                                   const IblShaderBytecode& shaders,
                                   IblResources& outIbl) noexcept {
    outIbl.Destroy(device);

    if (!hdrImage.IsValid()) {
        IX_LOG_ERROR("IblBuilder", "BuildFromHdrImage rejected invalid HdrImageData.");
        return false;
    }
    if (!IsPowerOfTwo(desc.envCubemapSize) || desc.envCubemapSize < 16U ||
        !IsPowerOfTwo(desc.irradianceSize) || desc.irradianceSize < 8U ||
        !IsPowerOfTwo(desc.prefilterSize) || desc.prefilterSize < 16U ||
        !IsPowerOfTwo(desc.brdfLutSize) || desc.brdfLutSize < 16U) {
        IX_LOG_ERROR("IblBuilder", "BuildFromHdrImage rejected non-power-of-two or too-small dimensions.");
        return false;
    }
    if (desc.prefilterMipLevels == 0U || desc.prefilterMipLevels > MaxMipLevels(desc.prefilterSize)) {
        IX_LOG_ERROR("IblBuilder", "BuildFromHdrImage rejected invalid prefilterMipLevels (%u).",
                     desc.prefilterMipLevels);
        return false;
    }
    if (shaders.brdfLutSpirv.empty() || shaders.equirectToCubeSpirv.empty() ||
        shaders.irradianceSpirv.empty() || shaders.prefilterSpirv.empty()) {
        IX_LOG_ERROR("IblBuilder", "BuildFromHdrImage rejected empty compute SPIR-V bytecode.");
        return false;
    }

    // Track all temporary RHI objects so every exit path cleans up with zero leaks.
    RhiTextureHandle             equirectTex{};
    RhiShaderHandle              brdfShader{};
    RhiShaderHandle              equirectShader{};
    RhiShaderHandle              irradianceShader{};
    RhiShaderHandle              prefilterShader{};
    RhiDescriptorSetLayoutHandle brdfLayout{};
    RhiDescriptorSetLayoutHandle samplerAndCubeLayout{};
    RhiPipelineHandle            brdfPipe{};
    RhiPipelineHandle            equirectPipe{};
    RhiPipelineHandle            irradiancePipe{};
    RhiPipelineHandle            prefilterPipe{};
    RhiDescriptorSetHandle       brdfSet{};
    RhiDescriptorSetHandle       equirectSet{};
    RhiDescriptorSetHandle       irradianceSet{};
    std::vector<RhiDescriptorSetHandle> prefilterSets;

    auto cleanupTemps = [&]() noexcept {
        for (RhiDescriptorSetHandle& set : prefilterSets) {
            if (set.IsValid()) {
                device.DestroyDescriptorSet(set);
                set = {};
            }
        }
        prefilterSets.clear();

        if (irradianceSet.IsValid())  { device.DestroyDescriptorSet(irradianceSet);  irradianceSet  = {}; }
        if (equirectSet.IsValid())    { device.DestroyDescriptorSet(equirectSet);    equirectSet    = {}; }
        if (brdfSet.IsValid())        { device.DestroyDescriptorSet(brdfSet);        brdfSet        = {}; }
        if (prefilterPipe.IsValid())  { device.DestroyPipeline(prefilterPipe);       prefilterPipe  = {}; }
        if (irradiancePipe.IsValid()) { device.DestroyPipeline(irradiancePipe);      irradiancePipe = {}; }
        if (equirectPipe.IsValid())   { device.DestroyPipeline(equirectPipe);        equirectPipe   = {}; }
        if (brdfPipe.IsValid())       { device.DestroyPipeline(brdfPipe);            brdfPipe       = {}; }
        if (samplerAndCubeLayout.IsValid()) {
            device.DestroyDescriptorSetLayout(samplerAndCubeLayout);
            samplerAndCubeLayout = {};
        }
        if (brdfLayout.IsValid())     { device.DestroyDescriptorSetLayout(brdfLayout); brdfLayout = {}; }
        if (prefilterShader.IsValid())  { device.DestroyShader(prefilterShader);  prefilterShader  = {}; }
        if (irradianceShader.IsValid()) { device.DestroyShader(irradianceShader); irradianceShader = {}; }
        if (equirectShader.IsValid())   { device.DestroyShader(equirectShader);   equirectShader   = {}; }
        if (brdfShader.IsValid())       { device.DestroyShader(brdfShader);       brdfShader       = {}; }
        if (equirectTex.IsValid())      { device.DestroyTexture(equirectTex);     equirectTex      = {}; }
    };

    auto fail = [&](const char* msg) noexcept {
        IX_LOG_ERROR("IblBuilder", "%s", msg);
        cleanupTemps();
        outIbl.Destroy(device);
        return false;
    };

    // 1. Upload temporary equirectangular HDR texture (RGBA32_FLOAT)
    equirectTex = device.CreateTexture(RhiTextureDesc{
        hdrImage.width,
        hdrImage.height,
        1U,
        RhiFormat::RGBA32_FLOAT,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "IblTempEquirectHDR"
    });
    if (!equirectTex.IsValid()) {
        return fail("Failed to create temporary equirectangular HDR texture.");
    }
    const usize hdrBytes = hdrImage.pixels.size() * sizeof(f32);
    if (!device.UploadTextureData(equirectTex,
                                  hdrImage.pixels.data(),
                                  hdrBytes,
                                  hdrImage.width,
                                  hdrImage.height,
                                  RhiFormat::RGBA32_FLOAT)) {
        return fail("Failed to upload equirectangular HDR texture data.");
    }

    // 2. Create output IBL textures and samplers
    outIbl.prefilterMipLevels = desc.prefilterMipLevels;
    outIbl.brdfLut = device.CreateTexture(RhiTextureDesc{
        desc.brdfLutSize,
        desc.brdfLutSize,
        1U,
        RhiFormat::R16G16_FLOAT,
        RhiTextureUsage::Storage | RhiTextureUsage::Sampled,
        "IblBrdfLut"
    });

    RhiTextureDesc envDesc{};
    envDesc.width       = desc.envCubemapSize;
    envDesc.height      = desc.envCubemapSize;
    envDesc.mipLevels   = 1U;
    envDesc.format      = RhiFormat::RGBA16_FLOAT;
    envDesc.usage       = RhiTextureUsage::Storage | RhiTextureUsage::Sampled;
    envDesc.debugName   = "IblEnvCubemap";
    envDesc.type        = RhiTextureType::TextureCube;
    envDesc.arrayLayers = 6U;
    outIbl.envCubemap   = device.CreateTexture(envDesc);

    RhiTextureDesc irrDesc = envDesc;
    irrDesc.width          = desc.irradianceSize;
    irrDesc.height         = desc.irradianceSize;
    irrDesc.debugName      = "IblIrradianceMap";
    outIbl.irradianceMap   = device.CreateTexture(irrDesc);

    RhiTextureDesc prefDesc = envDesc;
    prefDesc.width          = desc.prefilterSize;
    prefDesc.height         = desc.prefilterSize;
    prefDesc.mipLevels      = desc.prefilterMipLevels;
    prefDesc.debugName      = "IblPrefilteredEnvMap";
    outIbl.prefilteredEnvMap = device.CreateTexture(prefDesc);

    RhiSamplerDesc cubeSamplerDesc{};
    cubeSamplerDesc.minFilter     = RhiFilterMode::Linear;
    cubeSamplerDesc.magFilter     = RhiFilterMode::Linear;
    cubeSamplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    cubeSamplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    cubeSamplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    cubeSamplerDesc.maxAnisotropy = 0.0f;
    cubeSamplerDesc.debugName     = "IblCubeSampler";
    outIbl.cubeSampler = device.CreateSampler(cubeSamplerDesc);

    RhiSamplerDesc lutSamplerDesc = cubeSamplerDesc;
    lutSamplerDesc.maxAnisotropy  = 1.0f;
    lutSamplerDesc.debugName      = "IblLutSampler";
    outIbl.lutSampler = device.CreateSampler(lutSamplerDesc);

    if (!outIbl.IsValid()) {
        return fail("Failed to allocate output IBL textures/samplers.");
    }

    // 3. Create temporary shaders, layouts, and compute pipelines
    brdfShader       = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, shaders.brdfLutSpirv, "main", "IblBrdfLutCS"});
    equirectShader   = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, shaders.equirectToCubeSpirv, "main", "IblEquirectCS"});
    irradianceShader = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, shaders.irradianceSpirv, "main", "IblIrradianceCS"});
    prefilterShader  = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, shaders.prefilterSpirv, "main", "IblPrefilterCS"});
    if (!brdfShader.IsValid() || !equirectShader.IsValid() ||
        !irradianceShader.IsValid() || !prefilterShader.IsValid()) {
        return fail("Failed to create IBL compute shaders.");
    }

    RhiDescriptorSetLayoutDesc brdfLayoutDesc{};
    brdfLayoutDesc.bindingCount = 1U;
    brdfLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    brdfLayout = device.CreateDescriptorSetLayout(brdfLayoutDesc);

    RhiDescriptorSetLayoutDesc cubeLayoutDesc{};
    cubeLayoutDesc.bindingCount = 2U;
    cubeLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    cubeLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    samplerAndCubeLayout = device.CreateDescriptorSetLayout(cubeLayoutDesc);

    if (!brdfLayout.IsValid() || !samplerAndCubeLayout.IsValid()) {
        return fail("Failed to create IBL descriptor set layouts.");
    }

    const RhiPushConstantRange brdfPushRange{RhiShaderStageFlags::Compute, 0U, sizeof(BrdfPushConstants)};
    const RhiPushConstantRange facePushRange{RhiShaderStageFlags::Compute, 0U, sizeof(CubeFacePushConstants)};
    const RhiPushConstantRange prefPushRange{RhiShaderStageFlags::Compute, 0U, sizeof(PrefilterPushConstants)};

    brdfPipe = device.CreateComputePipeline(RhiComputePipelineDesc{
        brdfShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&brdfLayout, 1U),
        std::span<const RhiPushConstantRange>(&brdfPushRange, 1U),
        "IblBrdfLutPipe"
    });
    equirectPipe = device.CreateComputePipeline(RhiComputePipelineDesc{
        equirectShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&samplerAndCubeLayout, 1U),
        std::span<const RhiPushConstantRange>(&facePushRange, 1U),
        "IblEquirectPipe"
    });
    irradiancePipe = device.CreateComputePipeline(RhiComputePipelineDesc{
        irradianceShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&samplerAndCubeLayout, 1U),
        std::span<const RhiPushConstantRange>(&facePushRange, 1U),
        "IblIrradiancePipe"
    });
    prefilterPipe = device.CreateComputePipeline(RhiComputePipelineDesc{
        prefilterShader,
        std::span<const RhiDescriptorSetLayoutHandle>(&samplerAndCubeLayout, 1U),
        std::span<const RhiPushConstantRange>(&prefPushRange, 1U),
        "IblPrefilterPipe"
    });
    if (!brdfPipe.IsValid() || !equirectPipe.IsValid() ||
        !irradiancePipe.IsValid() || !prefilterPipe.IsValid()) {
        return fail("Failed to create IBL compute pipelines.");
    }

    // 4. Allocate and update independent descriptor sets (one per prefilter mip)
    brdfSet       = device.CreateDescriptorSet(brdfLayout);
    equirectSet   = device.CreateDescriptorSet(samplerAndCubeLayout);
    irradianceSet = device.CreateDescriptorSet(samplerAndCubeLayout);
    if (!brdfSet.IsValid() || !equirectSet.IsValid() || !irradianceSet.IsValid()) {
        return fail("Failed to allocate IBL compute descriptor sets.");
    }

    {
        RhiDescriptorWrite wBrdf{};
        wBrdf.set     = brdfSet;
        wBrdf.binding = 0U;
        wBrdf.type    = RhiDescriptorType::StorageImage;
        wBrdf.texture = outIbl.brdfLut;
        if (!device.UpdateDescriptorSet(wBrdf)) {
            return fail("Failed to update BRDF LUT descriptor set.");
        }

        RhiDescriptorWrite wEqSrc{};
        wEqSrc.set     = equirectSet;
        wEqSrc.binding = 0U;
        wEqSrc.type    = RhiDescriptorType::CombinedImageSampler;
        wEqSrc.texture = equirectTex;
        wEqSrc.sampler = outIbl.cubeSampler;

        RhiDescriptorWrite wEqDst{};
        wEqDst.set             = equirectSet;
        wEqDst.binding         = 1U;
        wEqDst.type            = RhiDescriptorType::StorageImage;
        wEqDst.texture         = outIbl.envCubemap;
        wEqDst.mipLevel        = 0U;
        wEqDst.baseArrayLayer  = 0U;
        wEqDst.arrayLayerCount = 6U;
        if (!device.UpdateDescriptorSet(wEqSrc) || !device.UpdateDescriptorSet(wEqDst)) {
            return fail("Failed to update equirect-to-cube descriptor set.");
        }

        RhiDescriptorWrite wIrrSrc{};
        wIrrSrc.set     = irradianceSet;
        wIrrSrc.binding = 0U;
        wIrrSrc.type    = RhiDescriptorType::CombinedImageSampler;
        wIrrSrc.texture = outIbl.envCubemap;
        wIrrSrc.sampler = outIbl.cubeSampler;

        RhiDescriptorWrite wIrrDst{};
        wIrrDst.set             = irradianceSet;
        wIrrDst.binding         = 1U;
        wIrrDst.type            = RhiDescriptorType::StorageImage;
        wIrrDst.texture         = outIbl.irradianceMap;
        wIrrDst.mipLevel        = 0U;
        wIrrDst.baseArrayLayer  = 0U;
        wIrrDst.arrayLayerCount = 6U;
        if (!device.UpdateDescriptorSet(wIrrSrc) || !device.UpdateDescriptorSet(wIrrDst)) {
            return fail("Failed to update irradiance descriptor set.");
        }
    }

    prefilterSets.resize(desc.prefilterMipLevels);
    for (u32 mip = 0U; mip < desc.prefilterMipLevels; ++mip) {
        prefilterSets[mip] = device.CreateDescriptorSet(samplerAndCubeLayout);
        if (!prefilterSets[mip].IsValid()) {
            return fail("Failed to allocate prefilter mip descriptor set.");
        }

        RhiDescriptorWrite wSrc{};
        wSrc.set     = prefilterSets[mip];
        wSrc.binding = 0U;
        wSrc.type    = RhiDescriptorType::CombinedImageSampler;
        wSrc.texture = outIbl.envCubemap;
        wSrc.sampler = outIbl.cubeSampler;

        RhiDescriptorWrite wDst{};
        wDst.set             = prefilterSets[mip];
        wDst.binding         = 1U;
        wDst.type            = RhiDescriptorType::StorageImage;
        wDst.texture         = outIbl.prefilteredEnvMap;
        wDst.mipLevel        = mip;
        wDst.baseArrayLayer  = 0U;
        wDst.arrayLayerCount = 6U;
        if (!device.UpdateDescriptorSet(wSrc) || !device.UpdateDescriptorSet(wDst)) {
            return fail("Failed to update prefilter mip descriptor set.");
        }
    }

    // 5. Record all IBL precomputation dispatches & layout transitions in one command list
    IRhiCommandList* cmd = device.BeginCommandList();
    if (cmd == nullptr) {
        return fail("Failed to begin command list for IBL precomputation.");
    }

    const RhiTextureSubresourceRange allSubresources{0U, kAllSubresources, 0U, kAllSubresources};

    const std::array<RhiTextureBarrier, 4> initBarriers{{
        {outIbl.brdfLut, RhiTextureLayout::Undefined, RhiTextureLayout::General,
         RhiPipelineStageFlags::TopOfPipe, RhiAccessFlags::None,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite, allSubresources},
        {outIbl.envCubemap, RhiTextureLayout::Undefined, RhiTextureLayout::General,
         RhiPipelineStageFlags::TopOfPipe, RhiAccessFlags::None,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite, allSubresources},
        {outIbl.irradianceMap, RhiTextureLayout::Undefined, RhiTextureLayout::General,
         RhiPipelineStageFlags::TopOfPipe, RhiAccessFlags::None,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite, allSubresources},
        {outIbl.prefilteredEnvMap, RhiTextureLayout::Undefined, RhiTextureLayout::General,
         RhiPipelineStageFlags::TopOfPipe, RhiAccessFlags::None,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite, allSubresources}
    }};
    if (!cmd->TextureBarrier(initBarriers)) {
        return fail("Initial IBL TextureBarrier failed.");
    }

    // 5a. BRDF LUT
    {
        const BrdfPushConstants pc{desc.brdfLutSize, desc.brdfLutSize};
        if (!cmd->BindComputePipeline(brdfPipe) ||
            !cmd->BindComputeDescriptorSet(0U, brdfPipe, brdfSet) ||
            !cmd->PushConstants(brdfPipe, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc) ||
            !cmd->Dispatch((desc.brdfLutSize + 7U) / 8U, (desc.brdfLutSize + 7U) / 8U, 1U)) {
            return fail("BRDF LUT compute dispatch failed.");
        }
    }

    // 5b. Equirectangular HDR -> Env Cubemap
    {
        const CubeFacePushConstants pc{desc.envCubemapSize, 0U};
        if (!cmd->BindComputePipeline(equirectPipe) ||
            !cmd->BindComputeDescriptorSet(0U, equirectPipe, equirectSet) ||
            !cmd->PushConstants(equirectPipe, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc) ||
            !cmd->Dispatch((desc.envCubemapSize + 7U) / 8U, (desc.envCubemapSize + 7U) / 8U, 6U)) {
            return fail("Equirect-to-cube compute dispatch failed.");
        }
    }

    // Barrier: envCubemap General (ShaderWrite) -> ShaderReadOnly (Compute ShaderRead)
    {
        const RhiTextureBarrier envToRead{
            outIbl.envCubemap,
            RhiTextureLayout::General,
            RhiTextureLayout::ShaderReadOnly,
            RhiPipelineStageFlags::ComputeShader,
            RhiAccessFlags::ShaderWrite,
            RhiPipelineStageFlags::ComputeShader,
            RhiAccessFlags::ShaderRead,
            allSubresources
        };
        if (!cmd->TextureBarrier(std::span<const RhiTextureBarrier>(&envToRead, 1U))) {
            return fail("envCubemap General->ShaderReadOnly barrier failed.");
        }
    }

    // 5c. Diffuse Irradiance Cubemap
    {
        const CubeFacePushConstants pc{desc.irradianceSize, 0U};
        if (!cmd->BindComputePipeline(irradiancePipe) ||
            !cmd->BindComputeDescriptorSet(0U, irradiancePipe, irradianceSet) ||
            !cmd->PushConstants(irradiancePipe, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc) ||
            !cmd->Dispatch((desc.irradianceSize + 7U) / 8U, (desc.irradianceSize + 7U) / 8U, 6U)) {
            return fail("Irradiance cubemap compute dispatch failed.");
        }
    }

    // 5d. Prefiltered Specular Environment Mip Chain
    {
        if (!cmd->BindComputePipeline(prefilterPipe)) {
            return fail("Failed to bind prefilter compute pipeline.");
        }
        for (u32 mip = 0U; mip < desc.prefilterMipLevels; ++mip) {
            const u32 mipSize   = MipDim(desc.prefilterSize, mip);
            const f32 roughness = (desc.prefilterMipLevels > 1U)
                                      ? (static_cast<f32>(mip) / static_cast<f32>(desc.prefilterMipLevels - 1U))
                                      : 0.0f;
            const PrefilterPushConstants pc{mipSize, roughness, 128U, 0U};
            if (!cmd->BindComputeDescriptorSet(0U, prefilterPipe, prefilterSets[mip]) ||
                !cmd->PushConstants(prefilterPipe, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc) ||
                !cmd->Dispatch((mipSize + 7U) / 8U, (mipSize + 7U) / 8U, 6U)) {
                return fail("Prefilter cubemap mip compute dispatch failed.");
            }
        }
    }

    // Final barriers: brdfLut, irradianceMap, prefilteredEnvMap -> ShaderReadOnly for FragmentShader
    const std::array<RhiTextureBarrier, 3> finalBarriers{{
        {outIbl.brdfLut, RhiTextureLayout::General, RhiTextureLayout::ShaderReadOnly,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite,
         RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::ShaderRead, allSubresources},
        {outIbl.irradianceMap, RhiTextureLayout::General, RhiTextureLayout::ShaderReadOnly,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite,
         RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::ShaderRead, allSubresources},
        {outIbl.prefilteredEnvMap, RhiTextureLayout::General, RhiTextureLayout::ShaderReadOnly,
         RhiPipelineStageFlags::ComputeShader, RhiAccessFlags::ShaderWrite,
         RhiPipelineStageFlags::FragmentShader, RhiAccessFlags::ShaderRead, allSubresources}
    }};
    if (!cmd->TextureBarrier(finalBarriers)) {
        return fail("Final IBL TextureBarrier failed.");
    }

    if (!cmd->End() || !device.SubmitCommandList(cmd, nullptr, 0U)) {
        return fail("Failed to submit IBL precomputation command list.");
    }

    device.WaitIdle();
    cleanupTemps();
    return true;
}

} // namespace ixion
