#include "ixion/core/Log.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshData.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

struct TestVertex {
    f32 pos[2];
    f32 color[3];
};

bool LoadSpirvFile(const std::string& path, std::vector<u32>& outWords) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }

    const std::streamsize byteSize = file.tellg();
    if (byteSize <= 0 || (byteSize % 4) != 0) {
        return false;
    }

    outWords.resize(static_cast<usize>(byteSize / 4));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(outWords.data()), byteSize);
    return file.good();
}

void TestBuffersVmaAndUploads(IRhiDevice& device) {
    // 1. GpuOnly Vertex Buffer (staging buffer path on discrete GPUs, direct on UMA)
    const std::array<TestVertex, 3> triangleVerts{{
        {{ 0.0f, -0.5f}, {1.0f, 0.2f, 0.2f}},
        {{-0.5f,  0.5f}, {0.2f, 1.0f, 0.2f}},
        {{ 0.5f,  0.5f}, {0.2f, 0.4f, 1.0f}}
    }};

    const RhiBufferDesc vbDesc{
        sizeof(triangleVerts),
        RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        "TestTriangleVB"
    };
    const RhiBufferHandle vb = device.CreateBuffer(vbDesc);
    IX_TEST_CHECK(vb.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 1);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes >= sizeof(triangleVerts));

    IX_TEST_CHECK(device.UploadBufferData(vb, triangleVerts.data(), sizeof(triangleVerts), 0));
    IX_TEST_CHECK(!device.UploadBufferData(vb, triangleVerts.data(), sizeof(triangleVerts), 16)); // Out of bounds

    // 2. CpuToGpu Uniform Buffer (direct mapped write path)
    const std::array<f32, 16> identityMat{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    const RhiBufferDesc uboDesc{
        sizeof(identityMat),
        RhiBufferUsage::Uniform,
        RhiMemoryUsage::CpuToGpu,
        "TestUBO"
    };
    const RhiBufferHandle ubo = device.CreateBuffer(uboDesc);
    IX_TEST_CHECK(ubo.IsValid());
    IX_TEST_CHECK(device.UploadBufferData(ubo, identityMat.data(), sizeof(identityMat), 0));
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 2);

    // 3. Stale handle protection
    device.DestroyBuffer(vb);
    IX_TEST_CHECK(!device.UploadBufferData(vb, triangleVerts.data(), sizeof(triangleVerts), 0));
    device.DestroyBuffer(ubo);
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 0);
}

void TestTexturesShadersAndPipeline(IRhiDevice& device) {
    // 1. Color & Depth textures via VMA
    const RhiTextureHandle colorTex = device.CreateTexture(RhiTextureDesc{
        256, 256, 1, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "TestColorTex"
    });
    const RhiTextureHandle depthTex = device.CreateTexture(RhiTextureDesc{
        256, 256, 1, RhiFormat::D32_FLOAT,
        RhiTextureUsage::DepthStencil,
        "TestDepthTex"
    });
    IX_TEST_CHECK(colorTex.IsValid());
    IX_TEST_CHECK(depthTex.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveTextures == 2);

    // 2. Invalid SPIR-V rejected, real SPIR-V accepted
    const std::array<u32, 2> badSpirv{0x12345678U, 0U};
    IX_TEST_CHECK(!device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, badSpirv, "main", "Bad"}).IsValid());

    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.vert.spv", vertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.frag.spv", fragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertSpirv, "main", "TestVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fragSpirv, "main", "TestFS"});
    IX_TEST_CHECK(vs.IsValid());
    IX_TEST_CHECK(fs.IsValid());

    // 3. Graphics pipeline with vertex input layout & CCW culling
    const std::array<RhiVertexBinding, 1> bindings{{
        {0, static_cast<u32>(sizeof(TestVertex)), false}
    }};
    const std::array<RhiVertexAttribute, 2> attributes{{
        {0, 0, RhiFormat::R32G32_FLOAT, 0},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(TestVertex, color))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader     = vs;
    pipeDesc.fragmentShader   = fs;
    pipeDesc.vertexBindings   = bindings;
    pipeDesc.vertexAttributes = attributes;
    pipeDesc.topology         = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode         = RhiCullMode::Back;
    pipeDesc.frontFace        = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat      = RhiFormat::BGRA8_SRGB;
    pipeDesc.depthFormat      = RhiFormat::D32_FLOAT;
    pipeDesc.depthTestEnable  = true;
    pipeDesc.depthWriteEnable = true;

    const RhiPipelineHandle pipe = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipe.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().livePipelines == 1);

    // 4. Clean teardown and leak verification
    device.WaitIdle();
    device.DestroyPipeline(pipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyTexture(depthTex);
    device.DestroyTexture(colorTex);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0);
}

struct DescTestVertex {
    f32 pos[2];
    f32 uv[2];
};

void TestSamplersTextureUploadDescriptorsAndPushConstants(IRhiDevice& device) {
    // 1. Samplers: invalid rejections, valid creation (0.0 and 16.0 clamped), stale handle protection
    RhiSamplerDesc badSampler{};
    badSampler.maxAnisotropy = -2.0f;
    IX_TEST_CHECK(!device.CreateSampler(badSampler).IsValid());
    badSampler.maxAnisotropy = std::numeric_limits<f32>::quiet_NaN();
    IX_TEST_CHECK(!device.CreateSampler(badSampler).IsValid());

    RhiSamplerDesc samplerDesc0{};
    samplerDesc0.minFilter     = RhiFilterMode::Nearest;
    samplerDesc0.magFilter     = RhiFilterMode::Linear;
    samplerDesc0.addressU      = RhiAddressMode::ClampToEdge;
    samplerDesc0.addressV      = RhiAddressMode::ClampToEdge;
    samplerDesc0.addressW      = RhiAddressMode::Repeat;
    samplerDesc0.maxAnisotropy = 0.0f;
    const RhiSamplerHandle sampler0 = device.CreateSampler(samplerDesc0);
    IX_TEST_CHECK(sampler0.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 1);

    RhiSamplerDesc samplerDescAniso{};
    samplerDescAniso.minFilter     = RhiFilterMode::Linear;
    samplerDescAniso.magFilter     = RhiFilterMode::Linear;
    samplerDescAniso.addressU      = RhiAddressMode::Repeat;
    samplerDescAniso.addressV      = RhiAddressMode::Repeat;
    samplerDescAniso.addressW      = RhiAddressMode::Repeat;
    samplerDescAniso.maxAnisotropy = 16.0f;
    const RhiSamplerHandle samplerAniso = device.CreateSampler(samplerDescAniso);
    IX_TEST_CHECK(samplerAniso.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 2);

    const RhiSamplerHandle staleSampler = device.CreateSampler(samplerDesc0);
    IX_TEST_CHECK(staleSampler.IsValid());
    device.DestroySampler(staleSampler);
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 2);

    // 2. UploadTextureData mip 0 (64x64 RGBA8 checkerboard) + rejections + no double-counting of GPU bytes
    constexpr u32 kTexW = 64;
    constexpr u32 kTexH = 64;
    std::vector<u8> checker(static_cast<usize>(kTexW) * static_cast<usize>(kTexH) * 4U, 0U);
    for (u32 y = 0; y < kTexH; ++y) {
        for (u32 x = 0; x < kTexW; ++x) {
            const bool isWhite = (((x / 8U) + (y / 8U)) % 2U) == 0U;
            const usize idx    = (static_cast<usize>(y) * kTexW + x) * 4U;
            const u8 c         = isWhite ? 255U : 40U;
            checker[idx + 0]   = c;
            checker[idx + 1]   = c;
            checker[idx + 2]   = c;
            checker[idx + 3]   = 255U;
        }
    }

    const RhiTextureHandle tex = device.CreateTexture(RhiTextureDesc{
        kTexW, kTexH, 1, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "CheckerTex"
    });
    const RhiTextureHandle texNoTransfer = device.CreateTexture(RhiTextureDesc{
        kTexW, kTexH, 1, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled,
        "NoTransferTex"
    });
    const RhiTextureHandle texDepth = device.CreateTexture(RhiTextureDesc{
        kTexW, kTexH, 1, RhiFormat::D32_FLOAT,
        RhiTextureUsage::DepthStencil | RhiTextureUsage::TransferDst,
        "DepthTex"
    });
    const RhiTextureHandle staleTex = device.CreateTexture(RhiTextureDesc{
        16, 16, 1, RhiFormat::RGBA8_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "StaleTex"
    });
    device.DestroyTexture(staleTex);

    IX_TEST_CHECK(tex.IsValid());
    IX_TEST_CHECK(texNoTransfer.IsValid());
    IX_TEST_CHECK(texDepth.IsValid());

    const usize gpuBytesBeforeUpload = device.GetResourceStats().allocatedGpuBytes;
    IX_TEST_CHECK(device.UploadTextureData(tex, checker.data(), checker.size(), kTexW, kTexH, RhiFormat::RGBA8_SRGB));
    // Re-upload from SHADER_READ_ONLY_OPTIMAL must also succeed cleanly
    IX_TEST_CHECK(device.UploadTextureData(tex, checker.data(), checker.size(), kTexW, kTexH, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == gpuBytesBeforeUpload);

    // Reject invalid UploadTextureData calls
    IX_TEST_CHECK(!device.UploadTextureData(tex, nullptr, checker.size(), kTexW, kTexH, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(tex, checker.data(), 0, kTexW, kTexH, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(tex, checker.data(), checker.size() - 4, kTexW, kTexH, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(tex, checker.data(), checker.size(), 32, kTexH, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(tex, checker.data(), checker.size(), kTexW, kTexH, RhiFormat::RGBA8_UNORM));
    IX_TEST_CHECK(!device.UploadTextureData(texNoTransfer, checker.data(), checker.size(), kTexW, kTexH, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texDepth, checker.data(), checker.size(), kTexW, kTexH, RhiFormat::D32_FLOAT));
    IX_TEST_CHECK(!device.UploadTextureData(staleTex, checker.data(), checker.size(), 16, 16, RhiFormat::RGBA8_SRGB));

    // 3. Descriptor Set Layouts, Descriptor Sets & UpdateDescriptorSet (UBO, SSBO, CombinedImageSampler)
    RhiDescriptorSetLayoutDesc emptyLayout{};
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(emptyLayout).IsValid());

    RhiDescriptorSetLayoutDesc dupLayout{};
    dupLayout.bindingCount = 2;
    dupLayout.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex};
    dupLayout.bindings[1]  = RhiDescriptorBinding{0, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Fragment};
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(dupLayout).IsValid());

    RhiDescriptorSetLayoutDesc set0LayoutDesc{};
    set0LayoutDesc.bindingCount = 2;
    set0LayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex};
    set0LayoutDesc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Fragment};
    set0LayoutDesc.debugName    = "Set0Layout";
    const RhiDescriptorSetLayoutHandle set0Layout = device.CreateDescriptorSetLayout(set0LayoutDesc);

    RhiDescriptorSetLayoutDesc set1LayoutDesc{};
    set1LayoutDesc.bindingCount = 1;
    set1LayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1LayoutDesc.debugName    = "Set1Layout";
    const RhiDescriptorSetLayoutHandle set1Layout = device.CreateDescriptorSetLayout(set1LayoutDesc);

    const RhiDescriptorSetLayoutHandle staleLayout = device.CreateDescriptorSetLayout(set1LayoutDesc);
    device.DestroyDescriptorSetLayout(staleLayout);

    IX_TEST_CHECK(set0Layout.IsValid());
    IX_TEST_CHECK(set1Layout.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorLayouts == 2);
    IX_TEST_CHECK(!device.CreateDescriptorSet(staleLayout).IsValid());

    const RhiDescriptorSetHandle set0     = device.CreateDescriptorSet(set0Layout);
    const RhiDescriptorSetHandle set1     = device.CreateDescriptorSet(set1Layout);
    const RhiDescriptorSetHandle staleSet = device.CreateDescriptorSet(set0Layout);
    device.DestroyDescriptorSet(staleSet);
    IX_TEST_CHECK(set0.IsValid());
    IX_TEST_CHECK(set1.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorSets == 2);

    const RhiBufferHandle ubo = device.CreateBuffer(RhiBufferDesc{
        sizeof(f32) * 16U, RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "DescUBO"
    });
    const RhiBufferHandle ssbo = device.CreateBuffer(RhiBufferDesc{
        sizeof(f32) * 4U, RhiBufferUsage::Storage, RhiMemoryUsage::CpuToGpu, "DescSSBO"
    });
    const RhiBufferHandle vbOnly = device.CreateBuffer(RhiBufferDesc{
        64, RhiBufferUsage::Vertex, RhiMemoryUsage::GpuOnly, "DescVBOnly"
    });
    const RhiBufferHandle staleBuf = device.CreateBuffer(RhiBufferDesc{
        64, RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "DescStaleBuf"
    });
    device.DestroyBuffer(staleBuf);

    const std::array<f32, 16> mvp{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const std::array<f32, 4>  tint{1.0f, 0.8f, 0.6f, 1.0f};
    IX_TEST_CHECK(device.UploadBufferData(ubo, mvp.data(), sizeof(mvp), 0));
    IX_TEST_CHECK(device.UploadBufferData(ssbo, tint.data(), sizeof(tint), 0));

    // Valid descriptor updates
    RhiDescriptorWrite wUbo{};
    wUbo.set          = set0;
    wUbo.binding      = 0;
    wUbo.type         = RhiDescriptorType::UniformBuffer;
    wUbo.buffer       = ubo;
    wUbo.bufferOffset = 0;
    wUbo.bufferRange  = 0; // VK_WHOLE_SIZE
    IX_TEST_CHECK(device.UpdateDescriptorSet(wUbo));

    RhiDescriptorWrite wSsbo{};
    wSsbo.set          = set0;
    wSsbo.binding      = 1;
    wSsbo.type         = RhiDescriptorType::StorageBuffer;
    wSsbo.buffer       = ssbo;
    wSsbo.bufferOffset = 0;
    wSsbo.bufferRange  = sizeof(tint);
    IX_TEST_CHECK(device.UpdateDescriptorSet(wSsbo));

    RhiDescriptorWrite wImg{};
    wImg.set     = set1;
    wImg.binding = 0;
    wImg.type    = RhiDescriptorType::CombinedImageSampler;
    wImg.texture = tex;
    wImg.sampler = samplerAniso;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wImg));

    // Reject invalid descriptor updates
    {
        RhiDescriptorWrite bad = wUbo;
        bad.set = staleSet;
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wUbo;
        bad.binding = 42;
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wImg;
        bad.set     = set0;
        bad.binding = 0; // Incompatible type (expects UniformBuffer)
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wUbo;
        bad.buffer = vbOnly; // Missing Uniform flag
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wUbo;
        bad.bufferOffset = sizeof(mvp); // Out of range
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wUbo;
        bad.buffer = staleBuf;
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wImg;
        bad.texture = texDepth; // Depth texture not valid for color CombinedImageSampler
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wImg;
        bad.texture = staleTex;
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));

        bad = wImg;
        bad.sampler = staleSampler;
        IX_TEST_CHECK(!device.UpdateDescriptorSet(bad));
    }

    // 4. Graphics Pipeline with 2 descriptor layouts + 16-byte push constants + depth D32_FLOAT
    std::vector<u32> descVertSpirv{};
    std::vector<u32> descFragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_desc_test.vert.spv", descVertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_desc_test.frag.spv", descFragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, descVertSpirv, "main", "DescVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, descFragSpirv, "main", "DescFS"});
    IX_TEST_CHECK(vs.IsValid());
    IX_TEST_CHECK(fs.IsValid());

    const std::array<RhiVertexBinding, 1> vBindings{{{0, static_cast<u32>(sizeof(DescTestVertex)), false}}};
    const std::array<RhiVertexAttribute, 2> vAttrs{{
        {0, 0, RhiFormat::R32G32_FLOAT, 0},
        {1, 0, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(DescTestVertex, uv))}
    }};
    const std::array<RhiDescriptorSetLayoutHandle, 2> layouts{set0Layout, set1Layout};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        {RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment, 0, 16}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader         = vs;
    pipeDesc.fragmentShader       = fs;
    pipeDesc.vertexBindings       = vBindings;
    pipeDesc.vertexAttributes     = vAttrs;
    pipeDesc.descriptorSetLayouts = layouts;
    pipeDesc.pushConstantRanges   = pushRanges;
    pipeDesc.topology             = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode             = RhiCullMode::Back;
    pipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat          = RhiFormat::BGRA8_SRGB;
    pipeDesc.depthFormat          = RhiFormat::D32_FLOAT;
    pipeDesc.depthTestEnable      = true;
    pipeDesc.depthWriteEnable     = true;

    // Pipeline rejection cases (> 128 B, unaligned, stale layout)
    {
        const std::array<RhiPushConstantRange, 1> tooBig{{{RhiShaderStageFlags::Vertex, 0, 132}}};
        RhiGraphicsPipelineDesc badPipe = pipeDesc;
        badPipe.pushConstantRanges      = tooBig;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(badPipe).IsValid());

        const std::array<RhiPushConstantRange, 1> unaligned{{{RhiShaderStageFlags::Vertex, 2, 16}}};
        badPipe.pushConstantRanges = unaligned;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(badPipe).IsValid());

        const std::array<RhiDescriptorSetLayoutHandle, 1> badLayouts{staleLayout};
        badPipe                    = pipeDesc;
        badPipe.descriptorSetLayouts = badLayouts;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(badPipe).IsValid());
    }

    const RhiPipelineHandle pipe = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipe.IsValid());

    const RhiPipelineHandle stalePipe = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(stalePipe.IsValid());
    device.DestroyPipeline(stalePipe);

    // 5. Command list recording & submission (offscreen, no swapchain)
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    cmd->BindPipeline(pipe);
    IX_TEST_CHECK(cmd->BindDescriptorSet(0, pipe, set0));
    IX_TEST_CHECK(cmd->BindDescriptorSet(1, pipe, set1));

    // BindDescriptorSet rejections
    IX_TEST_CHECK(!cmd->BindDescriptorSet(2, pipe, set0));      // Out-of-range setIndex
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, pipe, set1));      // Layout mismatch
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, stalePipe, set0)); // Stale pipeline
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, pipe, staleSet));  // Stale set

    const std::array<f32, 4>  pushVec{0.0f, 0.0f, 1.0f, 1.0f};
    const std::array<u32, 33> bigPush{};
    const RhiShaderStageFlags vfStages = RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment;
    IX_TEST_CHECK(cmd->PushConstants(pipe, vfStages, 0, 16, pushVec.data()));
    IX_TEST_CHECK(cmd->PushConstants(pipe, vfStages, 0, 8, pushVec.data()));

    // PushConstants rejections
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::Vertex, 0, 8, pushVec.data())); // Missing Fragment bit (VUID-01796)
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 0, 16, nullptr));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::None, 0, 16, pushVec.data()));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 0, 132, bigPush.data()));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 2, 8, pushVec.data()));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 0, 6, pushVec.data()));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::Compute, 0, 16, pushVec.data()));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages | RhiShaderStageFlags::Compute, 0, 16, pushVec.data()));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 8, 12, pushVec.data())); // Exceeds [0, 16)
    IX_TEST_CHECK(!cmd->PushConstants(stalePipe, vfStages, 0, 16, pushVec.data()));

    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0));

    // 6. Teardown & strict zero-leak verification
    device.WaitIdle();
    device.DestroyPipeline(pipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyDescriptorSet(set1);
    device.DestroyDescriptorSet(set0);
    device.DestroyDescriptorSetLayout(set1Layout);
    device.DestroyDescriptorSetLayout(set0Layout);
    device.DestroyBuffer(vbOnly);
    device.DestroyBuffer(ssbo);
    device.DestroyBuffer(ubo);
    device.DestroyTexture(texDepth);
    device.DestroyTexture(texNoTransfer);
    device.DestroyTexture(tex);
    device.DestroySampler(samplerAniso);
    device.DestroySampler(sampler0);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(stats.liveSamplers == 0);
    IX_TEST_CHECK(stats.liveDescriptorLayouts == 0);
    IX_TEST_CHECK(stats.liveDescriptorSets == 0);
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0);
}

void TestPerFrameUboDescriptorPattern(IRhiDevice& device) {
    constexpr u32 kFramesInFlight = 2;

    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 1;
    layoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex};
    layoutDesc.debugName    = "PerFrameUboLayout";
    const RhiDescriptorSetLayoutHandle uboLayout = device.CreateDescriptorSetLayout(layoutDesc);
    IX_TEST_CHECK(uboLayout.IsValid());

    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.vert.spv", vertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.frag.spv", fragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertSpirv, "main", "FrameVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fragSpirv, "main", "FrameFS"});
    IX_TEST_CHECK(vs.IsValid() && fs.IsValid());

    const std::array<RhiVertexBinding, 1> vBindings{{
        {0, static_cast<u32>(sizeof(TestVertex)), false}
    }};
    const std::array<RhiVertexAttribute, 2> vAttrs{{
        {0, 0, RhiFormat::R32G32_FLOAT, 0},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(TestVertex, color))}
    }};
    const std::array<RhiDescriptorSetLayoutHandle, 1> layouts{uboLayout};
    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader         = vs;
    pipeDesc.fragmentShader       = fs;
    pipeDesc.vertexBindings       = vBindings;
    pipeDesc.vertexAttributes     = vAttrs;
    pipeDesc.descriptorSetLayouts = layouts;
    pipeDesc.colorFormat          = RhiFormat::BGRA8_SRGB;
    const RhiPipelineHandle pipe  = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipe.IsValid());

    std::array<RhiBufferHandle, kFramesInFlight>        frameUbos{};
    std::array<RhiDescriptorSetHandle, kFramesInFlight> frameSets{};

    for (u32 f = 0; f < kFramesInFlight; ++f) {
        frameUbos[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(f32) * 16U,
            RhiBufferUsage::Uniform,
            RhiMemoryUsage::CpuToGpu,
            "FrameUBO"
        });
        frameSets[f] = device.CreateDescriptorSet(uboLayout);
        IX_TEST_CHECK(frameUbos[f].IsValid());
        IX_TEST_CHECK(frameSets[f].IsValid());

        RhiDescriptorWrite write{};
        write.set          = frameSets[f];
        write.binding      = 0;
        write.type         = RhiDescriptorType::UniformBuffer;
        write.buffer       = frameUbos[f];
        write.bufferOffset = 0;
        write.bufferRange  = sizeof(f32) * 16U;
        IX_TEST_CHECK(device.UpdateDescriptorSet(write));
    }

    // Simulate 4 consecutive frames rotating through frame-in-flight slots (0, 1, 0, 1)
    for (u32 tick = 0; tick < 4U; ++tick) {
        const u32 frameIndex = tick % kFramesInFlight;
        const std::array<f32, 16> mat{
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            static_cast<f32>(tick), 0.0f, 0.0f, 1.0f
        };
        IX_TEST_CHECK(device.UploadBufferData(frameUbos[frameIndex], mat.data(), sizeof(mat), 0));

        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        cmd->BindPipeline(pipe);
        IX_TEST_CHECK(cmd->BindDescriptorSet(0, pipe, frameSets[frameIndex]));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0));
    }

    device.WaitIdle();
    for (u32 f = 0; f < kFramesInFlight; ++f) {
        device.DestroyDescriptorSet(frameSets[f]);
        device.DestroyBuffer(frameUbos[f]);
    }
    device.DestroyPipeline(pipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyDescriptorSetLayout(uboLayout);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0);
}

void TestPbrPipelineAndMaterialBindings(IRhiDevice& device) {
    constexpr u32 kFramesInFlight = 2;

    // 1. Descriptor Set Layouts: Set 0 (SceneUBO) & Set 1 (MaterialUBO + 4 maps)
    RhiDescriptorSetLayoutDesc set0Desc{};
    set0Desc.bindingCount = 1;
    set0Desc.bindings[0]  = RhiDescriptorBinding{
        0, RhiDescriptorType::UniformBuffer, 1,
        RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment
    };
    set0Desc.debugName = "PbrSceneLayout";
    const RhiDescriptorSetLayoutHandle set0Layout = device.CreateDescriptorSetLayout(set0Desc);
    IX_TEST_CHECK(set0Layout.IsValid());

    RhiDescriptorSetLayoutDesc set1Desc{};
    set1Desc.bindingCount = 5;
    set1Desc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[2]  = RhiDescriptorBinding{2, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[3]  = RhiDescriptorBinding{3, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.bindings[4]  = RhiDescriptorBinding{4, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    set1Desc.debugName    = "PbrMaterialLayout";
    const RhiDescriptorSetLayoutHandle set1Layout = device.CreateDescriptorSetLayout(set1Desc);
    IX_TEST_CHECK(set1Layout.IsValid());

    // 2. Scene UBOs (2 frames-in-flight) & Material UBO
    std::array<RhiBufferHandle, kFramesInFlight>        sceneUbos{};
    std::array<RhiDescriptorSetHandle, kFramesInFlight> sceneSets{};

    Camera cam{};
    const SceneUniformData sceneData = BuildSceneUniform(
        cam, Vec3{0.4f, 0.8f, 0.4f}, Vec3{1.0f, 0.98f, 0.95f}, 3.0f, 0.2f, 0.0f);

    for (u32 f = 0; f < kFramesInFlight; ++f) {
        sceneUbos[f] = device.CreateBuffer(RhiBufferDesc{
            sizeof(SceneUniformData), RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "PbrSceneUBO"
        });
        sceneSets[f] = device.CreateDescriptorSet(set0Layout);
        IX_TEST_CHECK(sceneUbos[f].IsValid());
        IX_TEST_CHECK(sceneSets[f].IsValid());
        IX_TEST_CHECK(device.UploadBufferData(sceneUbos[f], &sceneData, sizeof(sceneData), 0));

        RhiDescriptorWrite write{};
        write.set          = sceneSets[f];
        write.binding      = 0;
        write.type         = RhiDescriptorType::UniformBuffer;
        write.buffer       = sceneUbos[f];
        write.bufferOffset = 0;
        write.bufferRange  = sizeof(SceneUniformData);
        IX_TEST_CHECK(device.UpdateDescriptorSet(write));
    }

    MaterialData matData{};
    matData.metallicFactor  = 0.8f;
    matData.roughnessFactor = 0.25f;
    const MaterialUniformData matGpu = PackMaterialUniform(
        matData,
        MaterialFlags::HasBaseColorMap | MaterialFlags::HasNormalMap | MaterialFlags::HasMetallicRoughnessMap);

    const RhiBufferHandle matUbo = device.CreateBuffer(RhiBufferDesc{
        sizeof(MaterialUniformData), RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "PbrMaterialUBO"
    });
    IX_TEST_CHECK(matUbo.IsValid());
    IX_TEST_CHECK(device.UploadBufferData(matUbo, &matGpu, sizeof(matGpu), 0));

    // 3. Fallback 1x1 textures (RGBA8_SRGB for color/emissive, RGBA8_UNORM for normal/MR) + anisotropic sampler
    const ImageData whiteImg = CreateDefaultWhiteImage();
    const ImageData normImg  = CreateDefaultFlatNormalImage();
    const ImageData mrImg    = CreateDefaultMetallicRoughnessImage();

    const auto createAndUploadTex = [&](const ImageData& img, RhiFormat fmt, const char* name) -> RhiTextureHandle {
        const RhiTextureHandle h = device.CreateTexture(RhiTextureDesc{
            img.width, img.height, 1, fmt,
            RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
            name
        });
        IX_TEST_CHECK(h.IsValid());
        IX_TEST_CHECK(device.UploadTextureData(h, img.pixels.data(), img.pixels.size(), img.width, img.height, fmt));
        return h;
    };

    const RhiTextureHandle whiteSrgbTex = createAndUploadTex(whiteImg, RhiFormat::RGBA8_SRGB, "FallbackWhiteSRGB");
    const RhiTextureHandle normalTex    = createAndUploadTex(normImg, RhiFormat::RGBA8_UNORM, "FallbackNormalUNORM");
    const RhiTextureHandle mrTex        = createAndUploadTex(mrImg, RhiFormat::RGBA8_UNORM, "FallbackMrUNORM");

    RhiSamplerDesc samplerDesc{};
    samplerDesc.minFilter     = RhiFilterMode::Linear;
    samplerDesc.magFilter     = RhiFilterMode::Linear;
    samplerDesc.addressU      = RhiAddressMode::Repeat;
    samplerDesc.addressV      = RhiAddressMode::Repeat;
    samplerDesc.addressW      = RhiAddressMode::Repeat;
    samplerDesc.maxAnisotropy = 8.0f;
    const RhiSamplerHandle sampler = device.CreateSampler(samplerDesc);
    IX_TEST_CHECK(sampler.IsValid());

    const RhiDescriptorSetHandle matSet = device.CreateDescriptorSet(set1Layout);
    IX_TEST_CHECK(matSet.IsValid());

    {
        RhiDescriptorWrite wMat{};
        wMat.set          = matSet;
        wMat.binding      = 0;
        wMat.type         = RhiDescriptorType::UniformBuffer;
        wMat.buffer       = matUbo;
        wMat.bufferOffset = 0;
        wMat.bufferRange  = sizeof(MaterialUniformData);
        IX_TEST_CHECK(device.UpdateDescriptorSet(wMat));

        const std::array<RhiTextureHandle, 4> slotTextures{whiteSrgbTex, normalTex, mrTex, whiteSrgbTex};
        for (u32 b = 0; b < 4U; ++b) {
            RhiDescriptorWrite wTex{};
            wTex.set     = matSet;
            wTex.binding = b + 1U;
            wTex.type    = RhiDescriptorType::CombinedImageSampler;
            wTex.texture = slotTextures[b];
            wTex.sampler = sampler;
            IX_TEST_CHECK(device.UpdateDescriptorSet(wTex));
        }
    }

    // 4. PBR Pipeline (Vertex3D stride 48, Set 0 + Set 1, PushConstants 128 B Vertex, D32_FLOAT)
    std::vector<u32> pbrVertSpirv{};
    std::vector<u32> pbrFragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/pbr_mesh.vert.spv", pbrVertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/pbr_mesh.frag.spv", pbrFragSpirv));
    constexpr u32 kSpirvVersion16 = 0x00010600U;
    IX_TEST_CHECK(pbrVertSpirv.size() >= 2U && pbrVertSpirv[1] == kSpirvVersion16);
    IX_TEST_CHECK(pbrFragSpirv.size() >= 2U && pbrFragSpirv[1] == kSpirvVersion16);

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, pbrVertSpirv, "main", "PbrVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, pbrFragSpirv, "main", "PbrFS"});
    IX_TEST_CHECK(vs.IsValid() && fs.IsValid());

    const std::array<RhiVertexBinding, 1> vBindings{{{0, static_cast<u32>(sizeof(Vertex3D)), false}}};
    const std::array<RhiVertexAttribute, 4> vAttrs{{
        {0, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, position))},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(Vertex3D, normal))},
        {2, 0, RhiFormat::R32G32_FLOAT, static_cast<u32>(offsetof(Vertex3D, uv))},
        {3, 0, RhiFormat::R32G32B32A32_FLOAT, static_cast<u32>(offsetof(Vertex3D, tangent))}
    }};
    const std::array<RhiDescriptorSetLayoutHandle, 2> pipeLayouts{set0Layout, set1Layout};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        {RhiShaderStageFlags::Vertex, 0, static_cast<u32>(sizeof(ObjectPushConstants))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader         = vs;
    pipeDesc.fragmentShader       = fs;
    pipeDesc.vertexBindings       = vBindings;
    pipeDesc.vertexAttributes     = vAttrs;
    pipeDesc.descriptorSetLayouts = pipeLayouts;
    pipeDesc.pushConstantRanges   = pushRanges;
    pipeDesc.topology             = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode             = RhiCullMode::Back;
    pipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat          = RhiFormat::BGRA8_SRGB;
    pipeDesc.depthFormat          = RhiFormat::D32_FLOAT;
    pipeDesc.depthTestEnable      = true;
    pipeDesc.depthWriteEnable     = true;
    pipeDesc.debugName            = "PbrTestPipeline";

    const RhiPipelineHandle pipeline = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipeline.IsValid());

    // 5. Upload Unit Cube VB + IB (GpuOnly) and validate offscreen command recording & submit
    const MeshData cube = CreateUnitCubeMesh();
    const usize vbBytes = cube.vertices.size() * sizeof(Vertex3D);
    const usize ibBytes = cube.indices.size() * sizeof(u32);

    const RhiBufferHandle vb = device.CreateBuffer(RhiBufferDesc{
        vbBytes, RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "CubeVB"
    });
    const RhiBufferHandle ib = device.CreateBuffer(RhiBufferDesc{
        ibBytes, RhiBufferUsage::Index | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "CubeIB"
    });
    IX_TEST_CHECK(vb.IsValid() && ib.IsValid());
    IX_TEST_CHECK(device.UploadBufferData(vb, cube.vertices.data(), vbBytes, 0));
    IX_TEST_CHECK(device.UploadBufferData(ib, cube.indices.data(), ibBytes, 0));

    const ObjectPushConstants push = BuildObjectPushConstants(Mat4(1.0f));
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    cmd->BindPipeline(pipeline);
    IX_TEST_CHECK(cmd->BindDescriptorSet(0, pipeline, sceneSets[0]));
    IX_TEST_CHECK(cmd->BindDescriptorSet(1, pipeline, matSet));
    IX_TEST_CHECK(cmd->PushConstants(pipeline, RhiShaderStageFlags::Vertex, 0, sizeof(ObjectPushConstants), &push));
    cmd->BindVertexBuffer(0, vb, 0);
    cmd->BindIndexBuffer(ib, 0, false);
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0));

    // 6. Strict teardown & leak verification
    device.WaitIdle();
    device.DestroyBuffer(ib);
    device.DestroyBuffer(vb);
    device.DestroyPipeline(pipeline);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyDescriptorSet(matSet);
    device.DestroySampler(sampler);
    device.DestroyTexture(mrTex);
    device.DestroyTexture(normalTex);
    device.DestroyTexture(whiteSrgbTex);
    device.DestroyBuffer(matUbo);
    for (u32 f = 0; f < kFramesInFlight; ++f) {
        device.DestroyDescriptorSet(sceneSets[f]);
        device.DestroyBuffer(sceneUbos[f]);
    }
    device.DestroyDescriptorSetLayout(set1Layout);
    device.DestroyDescriptorSetLayout(set0Layout);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion RHI Vulkan Resource (VMA + Buffer + Texture + Pipeline) test suite...");

    RhiDeviceDesc desc{};
    desc.preferredBackend  = RhiBackend::Vulkan;
    desc.appName           = "IxionRhiVulkanTests";
    desc.enableValidation  = true;
    desc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        IX_TEST_CHECK(device->GetBackend() == RhiBackend::Vulkan);
        const GpuCapabilities gpu = device->GetGpuCapabilities();
        IX_TEST_CHECK(gpu.probed);
        IX_TEST_CHECK(gpu.supportsVulkan);
        IX_TEST_CHECK(gpu.vramBytes > 0);

        TestBuffersVmaAndUploads(*device);
        TestTexturesShadersAndPipeline(*device);
        TestSamplersTextureUploadDescriptorsAndPushConstants(*device);
        TestPerFrameUboDescriptorPattern(*device);
        TestPbrPipelineAndMaterialBindings(*device);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RHI VULKAN TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RHI VULKAN TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}