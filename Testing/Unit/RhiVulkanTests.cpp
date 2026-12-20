#include "ixion/core/Log.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshData.h"
#include "ixion/render/RenderGraph.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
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

void TestComputeBarriersTransfersReadbackAndTimestamps(IRhiDevice& device) {
    struct ComputePushConstants {
        u32 elementCount = 0;
        u32 factor       = 0;
        u32 offset       = 0;
        u32 imageWidth   = 0;
    };

    constexpr u32   kElementCount = 256U;
    constexpr u32   kImageDim     = 16U; // 16 * 16 == 256
    constexpr u32   kFactor       = 3U;
    constexpr u32   kOffset       = 7U;
    constexpr usize kBufferBytes  = static_cast<usize>(kElementCount) * sizeof(u32);

    std::vector<u32> inData(kElementCount, 0U);
    for (u32 i = 0; i < kElementCount; ++i) {
        inData[i] = i + 1U;
    }

    const RhiBufferHandle inBuf = device.CreateBuffer(RhiBufferDesc{
        kBufferBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "CompInSSBO"
    });
    const RhiBufferHandle outBuf = device.CreateBuffer(RhiBufferDesc{
        kBufferBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc, RhiMemoryUsage::GpuOnly, "CompOutSSBO"
    });
    const RhiBufferHandle counterBuf = device.CreateBuffer(RhiBufferDesc{
        sizeof(u32), RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "CompCounterSSBO"
    });
    const RhiBufferHandle readbackOut = device.CreateBuffer(RhiBufferDesc{
        kBufferBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "CompReadbackOut"
    });
    const RhiBufferHandle readbackCounter = device.CreateBuffer(RhiBufferDesc{
        sizeof(u32), RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "CompReadbackCounter"
    });
    const RhiTextureHandle storageImg = device.CreateTexture(RhiTextureDesc{
        kImageDim, kImageDim, 1, RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::Storage | RhiTextureUsage::Sampled, "CompStorageImg"
    });

    IX_TEST_CHECK(inBuf.IsValid() && outBuf.IsValid() && counterBuf.IsValid());
    IX_TEST_CHECK(readbackOut.IsValid() && readbackCounter.IsValid() && storageImg.IsValid());
    IX_TEST_CHECK(device.UploadBufferData(inBuf, inData.data(), kBufferBytes, 0));

    // Readback rejection on GpuOnly buffer
    std::array<u32, 4> dummyOut{};
    IX_TEST_CHECK(!device.ReadbackBufferData(outBuf, dummyOut.data(), sizeof(dummyOut), 0));
    IX_TEST_CHECK(!device.ReadbackBufferData(readbackOut, nullptr, sizeof(dummyOut), 0));
    IX_TEST_CHECK(!device.ReadbackBufferData(readbackOut, dummyOut.data(), 0, 0));

    // Compute Descriptor Set Layout & Set
    RhiDescriptorSetLayoutDesc compLayoutDesc{};
    compLayoutDesc.bindingCount = 4;
    compLayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.bindings[2]  = RhiDescriptorBinding{2, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.bindings[3]  = RhiDescriptorBinding{3, RhiDescriptorType::StorageImage, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.debugName    = "CompTestLayout";
    const RhiDescriptorSetLayoutHandle compLayout = device.CreateDescriptorSetLayout(compLayoutDesc);
    const RhiDescriptorSetHandle       compSet    = device.CreateDescriptorSet(compLayout);
    IX_TEST_CHECK(compLayout.IsValid() && compSet.IsValid());

    {
        RhiDescriptorWrite w0{};
        w0.set = compSet; w0.binding = 0; w0.type = RhiDescriptorType::StorageBuffer; w0.buffer = inBuf;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w0));

        RhiDescriptorWrite w1{};
        w1.set = compSet; w1.binding = 1; w1.type = RhiDescriptorType::StorageBuffer; w1.buffer = outBuf;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w1));

        RhiDescriptorWrite w2{};
        w2.set = compSet; w2.binding = 2; w2.type = RhiDescriptorType::StorageBuffer; w2.buffer = counterBuf;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w2));

        RhiDescriptorWrite w3{};
        w3.set = compSet; w3.binding = 3; w3.type = RhiDescriptorType::StorageImage; w3.texture = storageImg;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w3));
    }

    // Load SPIR-V 1.6 compute shader and create Compute pipeline
    std::vector<u32> compSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_compute_test.comp.spv", compSpirv));
    const RhiShaderHandle cs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, compSpirv, "main", "CompTestCS"});
    IX_TEST_CHECK(cs.IsValid());

    const std::array<RhiDescriptorSetLayoutHandle, 1> layouts{compLayout};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        {RhiShaderStageFlags::Compute, 0, static_cast<u32>(sizeof(ComputePushConstants))}
    }};
    RhiComputePipelineDesc compPipeDesc{};
    compPipeDesc.computeShader        = cs;
    compPipeDesc.descriptorSetLayouts = layouts;
    compPipeDesc.pushConstantRanges   = pushRanges;
    compPipeDesc.debugName            = "CompTestPipeline";
    const RhiPipelineHandle compPipe  = device.CreateComputePipeline(compPipeDesc);
    IX_TEST_CHECK(compPipe.IsValid());

    // Timestamp QueryPool
    const bool hasTimestamps = device.GetGpuCapabilities().supportsTimestampQueries;
    RhiQueryPoolHandle queryPool{};
    if (hasTimestamps) {
        IX_TEST_CHECK(!device.CreateTimestampQueryPool(RhiQueryPoolDesc{0, "BadPool"}).IsValid());
        queryPool = device.CreateTimestampQueryPool(RhiQueryPoolDesc{4, "CompTimestamps"});
        IX_TEST_CHECK(queryPool.IsValid());
        IX_TEST_CHECK(device.GetResourceStats().liveQueryPools == 1U);
    }

    // Record compute + transfers + barriers + timestamps
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    // Rejections before binding compute pipeline
    IX_TEST_CHECK(!cmd->Dispatch(1, 1, 1));
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, compPipe, compSet)); // Graphics bind must reject Compute pipeline

    if (hasTimestamps) {
        IX_TEST_CHECK(cmd->ResetQueryPool(queryPool, 0, 4));
        IX_TEST_CHECK(cmd->WriteTimestamp(queryPool, 0, RhiPipelineStageFlags::TopOfPipe));
        // Multi-bit stage must be rejected cleanly (avoids VUID-vkCmdWriteTimestamp-pipelineStage-04074)
        IX_TEST_CHECK(!cmd->WriteTimestamp(queryPool, 1, RhiPipelineStageFlags::TopOfPipe | RhiPipelineStageFlags::BottomOfPipe));
    }

    IX_TEST_CHECK(cmd->FillBuffer(counterBuf, 0, sizeof(u32), 0U));
    IX_TEST_CHECK(!cmd->FillBuffer(counterBuf, 2, sizeof(u32), 0U)); // Misaligned

    RhiTextureBarrier imgToGeneral{};
    imgToGeneral.texture   = storageImg;
    imgToGeneral.oldLayout = RhiTextureLayout::Undefined;
    imgToGeneral.newLayout = RhiTextureLayout::General;
    imgToGeneral.srcStage  = RhiPipelineStageFlags::TopOfPipe;
    imgToGeneral.srcAccess = RhiAccessFlags::None;
    imgToGeneral.dstStage  = RhiPipelineStageFlags::ComputeShader;
    imgToGeneral.dstAccess = RhiAccessFlags::ShaderWrite;
    IX_TEST_CHECK(cmd->TextureBarrier(std::array<RhiTextureBarrier, 1>{imgToGeneral}));

    RhiBufferBarrier counterToCompute{};
    counterToCompute.buffer    = counterBuf;
    counterToCompute.srcStage  = RhiPipelineStageFlags::Transfer;
    counterToCompute.srcAccess = RhiAccessFlags::TransferWrite;
    counterToCompute.dstStage  = RhiPipelineStageFlags::ComputeShader;
    counterToCompute.dstAccess = RhiAccessFlags::ShaderRead | RhiAccessFlags::ShaderWrite;
    IX_TEST_CHECK(cmd->BufferBarrier(std::array<RhiBufferBarrier, 1>{counterToCompute}));

    IX_TEST_CHECK(cmd->BindComputePipeline(compPipe));
    IX_TEST_CHECK(cmd->BindComputeDescriptorSet(0, compPipe, compSet));
    const ComputePushConstants push{kElementCount, kFactor, kOffset, kImageDim};
    IX_TEST_CHECK(cmd->PushConstants(compPipe, RhiShaderStageFlags::Compute, 0, sizeof(push), &push));
    IX_TEST_CHECK(!cmd->Dispatch(0, 1, 1));
    IX_TEST_CHECK(cmd->Dispatch(kElementCount / 64U, 1, 1));

    std::array<RhiBufferBarrier, 2> computeToTransfer{};
    computeToTransfer[0].buffer    = outBuf;
    computeToTransfer[0].srcStage  = RhiPipelineStageFlags::ComputeShader;
    computeToTransfer[0].srcAccess = RhiAccessFlags::ShaderWrite;
    computeToTransfer[0].dstStage  = RhiPipelineStageFlags::Transfer;
    computeToTransfer[0].dstAccess = RhiAccessFlags::TransferRead;
    computeToTransfer[1].buffer    = counterBuf;
    computeToTransfer[1].srcStage  = RhiPipelineStageFlags::ComputeShader;
    computeToTransfer[1].srcAccess = RhiAccessFlags::ShaderWrite;
    computeToTransfer[1].dstStage  = RhiPipelineStageFlags::Transfer;
    computeToTransfer[1].dstAccess = RhiAccessFlags::TransferRead;
    IX_TEST_CHECK(cmd->BufferBarrier(computeToTransfer));

    IX_TEST_CHECK(cmd->CopyBuffer(outBuf, 0, readbackOut, 0, kBufferBytes));
    IX_TEST_CHECK(cmd->CopyBuffer(counterBuf, 0, readbackCounter, 0, sizeof(u32)));

    std::array<RhiBufferBarrier, 2> transferToHost{};
    transferToHost[0].buffer    = readbackOut;
    transferToHost[0].srcStage  = RhiPipelineStageFlags::Transfer;
    transferToHost[0].srcAccess = RhiAccessFlags::TransferWrite;
    transferToHost[0].dstStage  = RhiPipelineStageFlags::Host;
    transferToHost[0].dstAccess = RhiAccessFlags::HostRead;
    transferToHost[1].buffer    = readbackCounter;
    transferToHost[1].srcStage  = RhiPipelineStageFlags::Transfer;
    transferToHost[1].srcAccess = RhiAccessFlags::TransferWrite;
    transferToHost[1].dstStage  = RhiPipelineStageFlags::Host;
    transferToHost[1].dstAccess = RhiAccessFlags::HostRead;
    IX_TEST_CHECK(cmd->BufferBarrier(transferToHost));

    if (hasTimestamps) {
        IX_TEST_CHECK(cmd->WriteTimestamp(queryPool, 1, RhiPipelineStageFlags::BottomOfPipe));
    }

    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0));
    device.WaitIdle();

    // Verify exact bit-for-bit GPU compute output & atomic counter via ReadbackBufferData
    std::vector<u32> outHost(kElementCount, 0U);
    u32              counterHost = 0U;
    IX_TEST_CHECK(device.ReadbackBufferData(readbackOut, outHost.data(), kBufferBytes, 0));
    IX_TEST_CHECK(device.ReadbackBufferData(readbackCounter, &counterHost, sizeof(u32), 0));
    IX_TEST_CHECK(counterHost == kElementCount);

    bool allExactMatch = true;
    for (u32 i = 0; i < kElementCount; ++i) {
        const u32 expected = inData[i] * kFactor + kOffset;
        if (outHost[i] != expected) {
            allExactMatch = false;
            break;
        }
    }
    IX_TEST_CHECK(allExactMatch);

    if (hasTimestamps) {
        std::array<u64, 2> timestamps{};
        IX_TEST_CHECK(device.ResolveTimestampQueries(queryPool, 0, 2, timestamps));
        IX_TEST_CHECK(timestamps[1] >= timestamps[0]);
        device.DestroyQueryPool(queryPool);
        IX_TEST_CHECK(!device.ResolveTimestampQueries(queryPool, 0, 2, timestamps)); // Stale pool
    }

    device.DestroyPipeline(compPipe);
    device.DestroyShader(cs);
    device.DestroyDescriptorSet(compSet);
    device.DestroyDescriptorSetLayout(compLayout);
    device.DestroyTexture(storageImg);
    device.DestroyBuffer(readbackCounter);
    device.DestroyBuffer(readbackOut);
    device.DestroyBuffer(counterBuf);
    device.DestroyBuffer(outBuf);
    device.DestroyBuffer(inBuf);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.liveQueryPools == 0U);
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestOffscreenPassesDepthOnlyBindlessAndInvalidation(IRhiDevice& device) {
    // 1. Multi-layer & Cubemap textures + parity rejections
    RhiTextureDesc badCube{};
    badCube.width       = 16;
    badCube.height      = 8; // Non-square cubemap rejected
    badCube.mipLevels   = 1;
    badCube.format      = RhiFormat::RGBA16_FLOAT;
    badCube.usage       = RhiTextureUsage::Sampled;
    badCube.type        = RhiTextureType::TextureCube;
    badCube.arrayLayers = 6;
    IX_TEST_CHECK(!device.CreateTexture(badCube).IsValid());

    RhiTextureDesc hdrColorDesc{};
    hdrColorDesc.width     = 64;
    hdrColorDesc.height    = 64;
    hdrColorDesc.mipLevels = 3;
    hdrColorDesc.format    = RhiFormat::RGBA16_FLOAT;
    hdrColorDesc.usage     = RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled;
    hdrColorDesc.debugName = "OffscreenHDR";
    const RhiTextureHandle hdrColor = device.CreateTexture(hdrColorDesc);

    RhiTextureDesc csmDepthDesc{};
    csmDepthDesc.width       = 64;
    csmDepthDesc.height      = 64;
    csmDepthDesc.mipLevels   = 1;
    csmDepthDesc.format      = RhiFormat::D32_FLOAT;
    csmDepthDesc.usage       = RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled;
    csmDepthDesc.debugName   = "CsmDepthArray";
    csmDepthDesc.type        = RhiTextureType::Texture2DArray;
    csmDepthDesc.arrayLayers = 2;
    const RhiTextureHandle csmDepth = device.CreateTexture(csmDepthDesc);

    RhiTextureDesc cubeDesc{};
    cubeDesc.width       = 16;
    cubeDesc.height      = 16;
    cubeDesc.mipLevels   = 3;
    cubeDesc.format      = RhiFormat::RGBA16_FLOAT;
    cubeDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::Storage;
    cubeDesc.debugName   = "IblCube";
    cubeDesc.type        = RhiTextureType::TextureCube;
    cubeDesc.arrayLayers = 6;
    const RhiTextureHandle iblCube = device.CreateTexture(cubeDesc);

    const RhiTextureHandle texSlot0 = device.CreateTexture(RhiTextureDesc{
        4, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "BindlessSlot0"
    });
    const RhiTextureHandle texSlot5 = device.CreateTexture(RhiTextureDesc{
        4, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "BindlessSlot5"
    });
    IX_TEST_CHECK(hdrColor.IsValid() && csmDepth.IsValid() && iblCube.IsValid() && texSlot0.IsValid() && texSlot5.IsValid());

    const std::array<u8, 4U * 4U * 4U> redPixels{
        255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255,
        255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255,
        255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255,
        255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255, 255, 40, 40, 255
    };
    const std::array<u8, 4U * 4U * 4U> greenPixels{
        40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255,
        40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255,
        40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255,
        40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255, 40, 255, 80, 255
    };
    IX_TEST_CHECK(device.UploadTextureData(texSlot0, redPixels.data(), redPixels.size(), 4, 4, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(device.UploadTextureData(texSlot5, greenPixels.data(), greenPixels.size(), 4, 4, RhiFormat::RGBA8_SRGB));

    // Shadow compare sampler + regular sampler
    RhiSamplerDesc shadowSamplerDesc{};
    shadowSamplerDesc.minFilter     = RhiFilterMode::Linear;
    shadowSamplerDesc.magFilter     = RhiFilterMode::Linear;
    shadowSamplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    shadowSamplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    shadowSamplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    shadowSamplerDesc.compareEnable = true;
    shadowSamplerDesc.compareOp     = RhiCompareOp::LessOrEqual;
    const RhiSamplerHandle shadowSampler = device.CreateSampler(shadowSamplerDesc);
    const RhiSamplerHandle linearSampler = device.CreateSampler(RhiSamplerDesc{});
    IX_TEST_CHECK(shadowSampler.IsValid() && linearSampler.IsValid());

    // Validate cubemap StorageImage (VK_IMAGE_VIEW_TYPE_2D_ARRAY) and CSM depth CombinedImageSampler
    RhiDescriptorSetLayoutDesc auxLayoutDesc{};
    auxLayoutDesc.bindingCount = 2;
    auxLayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    auxLayoutDesc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::StorageImage, 1, RhiShaderStageFlags::Compute};
    const RhiDescriptorSetLayoutHandle auxLayout = device.CreateDescriptorSetLayout(auxLayoutDesc);
    const RhiDescriptorSetHandle       auxSet    = device.CreateDescriptorSet(auxLayout);
    IX_TEST_CHECK(auxLayout.IsValid() && auxSet.IsValid());

    {
        RhiDescriptorWrite wShadow{};
        wShadow.set     = auxSet;
        wShadow.binding = 0;
        wShadow.type    = RhiDescriptorType::CombinedImageSampler;
        wShadow.texture = csmDepth;
        wShadow.sampler = shadowSampler;
        IX_TEST_CHECK(device.UpdateDescriptorSet(wShadow));

        RhiDescriptorWrite wCubeStorage{};
        wCubeStorage.set             = auxSet;
        wCubeStorage.binding         = 1;
        wCubeStorage.type            = RhiDescriptorType::StorageImage;
        wCubeStorage.texture         = iblCube;
        wCubeStorage.mipLevel        = 1;
        wCubeStorage.baseArrayLayer  = 0;
        wCubeStorage.arrayLayerCount = 6;
        IX_TEST_CHECK(device.UpdateDescriptorSet(wCubeStorage));
    }

    // 2. Bindless layout (rejection without updateAfterBindPool + valid layout with non-contiguous slots 0 & 5)
    RhiDescriptorSetLayoutDesc badBindless{};
    badBindless.bindingCount        = 1;
    badBindless.updateAfterBindPool = false;
    badBindless.bindings[0]         = RhiDescriptorBinding{
        0, RhiDescriptorType::CombinedImageSampler, 16, RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::PartiallyBound | RhiDescriptorBindingFlags::UpdateAfterBind
    };
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(badBindless).IsValid());

    const bool supportsBindless = device.GetGpuCapabilities().supportsBindless;
    RhiDescriptorSetLayoutHandle bindlessLayout{};
    RhiDescriptorSetHandle       bindlessSet{};
    if (supportsBindless) {
        RhiDescriptorSetLayoutDesc bindlessDesc = badBindless;
        bindlessDesc.updateAfterBindPool        = true;
        bindlessDesc.debugName                  = "BindlessTexLayout";
        bindlessLayout                          = device.CreateDescriptorSetLayout(bindlessDesc);
        IX_TEST_CHECK(bindlessLayout.IsValid());
        bindlessSet = device.CreateDescriptorSet(bindlessLayout);
        IX_TEST_CHECK(bindlessSet.IsValid());

        RhiDescriptorWrite w0{};
        w0.set          = bindlessSet;
        w0.binding      = 0;
        w0.arrayElement = 0;
        w0.type         = RhiDescriptorType::CombinedImageSampler;
        w0.texture      = texSlot0;
        w0.sampler      = linearSampler;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w0));

        RhiDescriptorWrite w5 = w0;
        w5.arrayElement       = 5;
        w5.texture            = texSlot5;
        IX_TEST_CHECK(device.UpdateDescriptorSet(w5));
    }

    // 3. Depth-only pipeline (CSM) & Offscreen HDR Bindless pipeline
    std::vector<u32> bindlessVertSpirv{};
    std::vector<u32> bindlessFragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_bindless_test.vert.spv", bindlessVertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_bindless_test.frag.spv", bindlessFragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, bindlessVertSpirv, "main", "BindlessVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, bindlessFragSpirv, "main", "BindlessFS"});
    IX_TEST_CHECK(vs.IsValid() && fs.IsValid());

    RhiGraphicsPipelineDesc depthOnlyDesc{};
    depthOnlyDesc.vertexShader     = vs;
    depthOnlyDesc.colorFormat      = RhiFormat::Unknown;
    depthOnlyDesc.depthFormat      = RhiFormat::D32_FLOAT;
    depthOnlyDesc.depthTestEnable  = true;
    depthOnlyDesc.depthWriteEnable = true;
    depthOnlyDesc.depthCompareOp   = RhiCompareOp::LessOrEqual;
    depthOnlyDesc.depthBiasEnable  = true;
    depthOnlyDesc.cullMode         = RhiCullMode::None;
    depthOnlyDesc.debugName        = "CsmDepthOnlyPipe";
    const RhiPipelineHandle depthOnlyPipe = device.CreateGraphicsPipeline(depthOnlyDesc);
    IX_TEST_CHECK(depthOnlyPipe.IsValid());

    RhiPipelineHandle hdrBindlessPipe{};
    if (supportsBindless) {
        const std::array<RhiDescriptorSetLayoutHandle, 1> bindlessLayouts{bindlessLayout};
        const std::array<RhiPushConstantRange, 1> pushRanges{{
            {RhiShaderStageFlags::Fragment, 0, sizeof(u32)}
        }};
        RhiGraphicsPipelineDesc hdrDesc{};
        hdrDesc.vertexShader         = vs;
        hdrDesc.fragmentShader       = fs;
        hdrDesc.descriptorSetLayouts = bindlessLayouts;
        hdrDesc.pushConstantRanges   = pushRanges;
        hdrDesc.colorFormat          = RhiFormat::RGBA16_FLOAT;
        hdrDesc.depthFormat          = RhiFormat::Unknown;
        hdrDesc.cullMode             = RhiCullMode::None;
        hdrDesc.debugName            = "HdrBindlessPipe";
        hdrBindlessPipe              = device.CreateGraphicsPipeline(hdrDesc);
        IX_TEST_CHECK(hdrBindlessPipe.IsValid());
    }

    // 4. Record Depth-Only pass (arrayLayer = 1 + SetDepthBias) + Offscreen HDR Bindless pass
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    // Cross-bind rejection: BindComputePipeline must reject graphics pipeline
    IX_TEST_CHECK(!cmd->BindComputePipeline(depthOnlyPipe));

    RhiTextureBarrier csmToDepth{};
    csmToDepth.texture                    = csmDepth;
    csmToDepth.oldLayout                  = RhiTextureLayout::Undefined;
    csmToDepth.newLayout                  = RhiTextureLayout::DepthStencilAttachment;
    csmToDepth.srcStage                   = RhiPipelineStageFlags::TopOfPipe;
    csmToDepth.srcAccess                  = RhiAccessFlags::None;
    csmToDepth.dstStage                   = RhiPipelineStageFlags::EarlyFragmentTests;
    csmToDepth.dstAccess                  = RhiAccessFlags::DepthStencilAttachmentWrite;
    csmToDepth.subresource.baseArrayLayer = 0;
    csmToDepth.subresource.arrayLayerCount = kAllSubresources;
    IX_TEST_CHECK(cmd->TextureBarrier(std::array<RhiTextureBarrier, 1>{csmToDepth}));

    RhiRenderPassBeginDesc csmRp{};
    csmRp.depthAttachment.texture    = csmDepth;
    csmRp.depthAttachment.arrayLayer = 1;
    csmRp.depthAttachment.loadOp     = RhiLoadOp::Clear;
    csmRp.depthAttachment.storeOp    = RhiStoreOp::Store;
    csmRp.depthAttachment.clearDepth = 1.0f;
    csmRp.renderWidth                = 64;
    csmRp.renderHeight               = 64;
    cmd->BeginRenderPass(csmRp);
    cmd->SetViewport(RhiViewport{0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f});
    cmd->SetScissor(RhiRect2D{0, 0, 64, 64});
    cmd->SetDepthBias(1.25f, 0.0f, 1.75f);
    cmd->BindPipeline(depthOnlyPipe);
    cmd->Draw(3, 1, 0, 0);
    cmd->EndRenderPass();

    RhiTextureBarrier csmToReadOnly{};
    csmToReadOnly.texture                    = csmDepth;
    csmToReadOnly.oldLayout                  = RhiTextureLayout::DepthStencilAttachment;
    csmToReadOnly.newLayout                  = RhiTextureLayout::DepthStencilReadOnly;
    csmToReadOnly.srcStage                   = RhiPipelineStageFlags::LateFragmentTests;
    csmToReadOnly.srcAccess                  = RhiAccessFlags::DepthStencilAttachmentWrite;
    csmToReadOnly.dstStage                   = RhiPipelineStageFlags::FragmentShader;
    csmToReadOnly.dstAccess                  = RhiAccessFlags::ShaderRead;
    csmToReadOnly.subresource.baseArrayLayer = 1;
    csmToReadOnly.subresource.arrayLayerCount = 1;
    IX_TEST_CHECK(cmd->TextureBarrier(std::array<RhiTextureBarrier, 1>{csmToReadOnly}));

    if (supportsBindless) {
        RhiRenderPassBeginDesc hdrRp{};
        hdrRp.colorAttachmentCount        = 1;
        hdrRp.colorAttachments[0].texture = hdrColor;
        hdrRp.colorAttachments[0].mipLevel = 0;
        hdrRp.colorAttachments[0].loadOp  = RhiLoadOp::Clear;
        hdrRp.colorAttachments[0].storeOp = RhiStoreOp::Store;
        hdrRp.renderWidth                 = 64;
        hdrRp.renderHeight                = 64;
        cmd->BeginRenderPass(hdrRp);
        cmd->SetViewport(RhiViewport{0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f});
        cmd->SetScissor(RhiRect2D{0, 0, 64, 64});
        cmd->BindPipeline(hdrBindlessPipe);
        IX_TEST_CHECK(cmd->BindDescriptorSet(0, hdrBindlessPipe, bindlessSet));
        const u32 texIdx5 = 5U;
        IX_TEST_CHECK(cmd->PushConstants(hdrBindlessPipe, RhiShaderStageFlags::Fragment, 0, sizeof(u32), &texIdx5));
        cmd->Draw(3, 1, 0, 0);
        cmd->EndRenderPass();

        RhiTextureBarrier hdrToSampled{};
        hdrToSampled.texture                  = hdrColor;
        hdrToSampled.oldLayout                = RhiTextureLayout::ColorAttachment;
        hdrToSampled.newLayout                = RhiTextureLayout::ShaderReadOnly;
        hdrToSampled.srcStage                 = RhiPipelineStageFlags::ColorAttachmentOutput;
        hdrToSampled.srcAccess                = RhiAccessFlags::ColorAttachmentWrite;
        hdrToSampled.dstStage                 = RhiPipelineStageFlags::FragmentShader;
        hdrToSampled.dstAccess                = RhiAccessFlags::ShaderRead;
        hdrToSampled.subresource.baseMipLevel = 0;
        hdrToSampled.subresource.mipLevelCount = 1;
        IX_TEST_CHECK(cmd->TextureBarrier(std::array<RhiTextureBarrier, 1>{hdrToSampled}));
    }

    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0));
    device.WaitIdle();

    // 5. Destroy offscreen textures first to explicitly verify cached VkFramebuffer invalidation
    device.DestroyTexture(hdrColor);
    device.DestroyTexture(csmDepth);
    device.DestroyTexture(iblCube);
    device.DestroyTexture(texSlot5);
    device.DestroyTexture(texSlot0);

    if (supportsBindless) {
        device.DestroyPipeline(hdrBindlessPipe);
        device.DestroyDescriptorSet(bindlessSet);
        device.DestroyDescriptorSetLayout(bindlessLayout);
    }
    device.DestroyPipeline(depthOnlyPipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyDescriptorSet(auxSet);
    device.DestroyDescriptorSetLayout(auxLayout);
    device.DestroySampler(linearSampler);
    device.DestroySampler(shadowSampler);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(finalStats.liveBuffers == 0U);
    IX_TEST_CHECK(finalStats.liveTextures == 0U);
    IX_TEST_CHECK(finalStats.liveShaders == 0U);
    IX_TEST_CHECK(finalStats.livePipelines == 0U);
    IX_TEST_CHECK(finalStats.liveSamplers == 0U);
    IX_TEST_CHECK(finalStats.liveDescriptorLayouts == 0U);
    IX_TEST_CHECK(finalStats.liveDescriptorSets == 0U);
    IX_TEST_CHECK(finalStats.liveQueryPools == 0U);
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0U);
    IX_TEST_CHECK(!finalStats.HasLeaks());
}

void TestRenderGraphEndToEndVulkan(IRhiDevice& device) {
    struct ComputePushConstants {
        u32 elementCount = 0U;
        u32 factor       = 0U;
        u32 offset       = 0U;
        u32 imageWidth   = 0U;
    };

    constexpr u32   kElementCount = 256U;
    constexpr u32   kImageDim     = 16U; // 16 * 16 == 256
    constexpr u32   kFactor       = 5U;
    constexpr u32   kOffset       = 11U;
    constexpr usize kBufferBytes  = static_cast<usize>(kElementCount) * sizeof(u32);

    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    std::vector<u32> compWords;
    std::vector<u32> vertWords;
    std::vector<u32> fragWords;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_compute_test.comp.spv", compWords));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_bindless_test.vert.spv", vertWords));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_bindless_test.frag.spv", fragWords));

    const RhiShaderHandle compShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Compute, compWords, "main", "RgCompShader"
    });
    const RhiShaderHandle vertShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, vertWords, "main", "RgBindlessVert"
    });
    const RhiShaderHandle fragShader = device.CreateShader(RhiShaderDesc{
        RhiShaderStage::Fragment, fragWords, "main", "RgBindlessFrag"
    });
    IX_TEST_CHECK(compShader.IsValid() && vertShader.IsValid() && fragShader.IsValid());

    // Compute layout & pipeline (set 0: 3 SSBOs + 1 StorageImage, push constants 16 B)
    RhiDescriptorSetLayoutDesc compLayoutDesc{};
    compLayoutDesc.bindingCount = 4U;
    compLayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.bindings[2]  = RhiDescriptorBinding{2, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    compLayoutDesc.bindings[3]  = RhiDescriptorBinding{3, RhiDescriptorType::StorageImage, 1, RhiShaderStageFlags::Compute};
    const RhiDescriptorSetLayoutHandle compLayout = device.CreateDescriptorSetLayout(compLayoutDesc);
    const RhiDescriptorSetHandle       compSet    = device.CreateDescriptorSet(compLayout);

    const RhiPushConstantRange compPushRange{
        RhiShaderStageFlags::Compute, 0U, sizeof(ComputePushConstants)
    };
    RhiComputePipelineDesc compPipeDesc{};
    compPipeDesc.computeShader        = compShader;
    compPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&compLayout, 1U);
    compPipeDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&compPushRange, 1U);
    compPipeDesc.debugName            = "RgComputePipe";
    const RhiPipelineHandle compPipe = device.CreateComputePipeline(compPipeDesc);

    // Bindless graphics layout & pipeline (set 0: sampler2D uTextures[16], push constant u32 texIndex)
    RhiDescriptorSetLayoutDesc bindlessLayoutDesc{};
    bindlessLayoutDesc.bindingCount        = 1U;
    bindlessLayoutDesc.updateAfterBindPool = true;
    bindlessLayoutDesc.bindings[0]         = RhiDescriptorBinding{
        0,
        RhiDescriptorType::CombinedImageSampler,
        16U,
        RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::PartiallyBound | RhiDescriptorBindingFlags::UpdateAfterBind
    };
    const RhiDescriptorSetLayoutHandle bindlessLayout = device.CreateDescriptorSetLayout(bindlessLayoutDesc);
    const RhiDescriptorSetHandle       bindlessSet    = device.CreateDescriptorSet(bindlessLayout);

    const RhiPushConstantRange gfxPushRange{RhiShaderStageFlags::Fragment, 0U, sizeof(u32)};
    RhiGraphicsPipelineDesc gfxPipeDesc{};
    gfxPipeDesc.vertexShader         = vertShader;
    gfxPipeDesc.fragmentShader       = fragShader;
    gfxPipeDesc.colorFormat          = RhiFormat::RGBA16_FLOAT;
    gfxPipeDesc.cullMode             = RhiCullMode::None;
    gfxPipeDesc.depthTestEnable      = false;
    gfxPipeDesc.depthWriteEnable     = false;
    gfxPipeDesc.descriptorSetLayouts = std::span<const RhiDescriptorSetLayoutHandle>(&bindlessLayout, 1U);
    gfxPipeDesc.pushConstantRanges   = std::span<const RhiPushConstantRange>(&gfxPushRange, 1U);
    gfxPipeDesc.debugName            = "RgBindlessOffscreenPipe";
    const RhiPipelineHandle gfxPipe = device.CreateGraphicsPipeline(gfxPipeDesc);

    const RhiSamplerHandle linearSampler = device.CreateSampler(RhiSamplerDesc{});

    // Imported GPU resources (input SSBO, offscreen HDR output texture, GpuToCpu readback buffers)
    std::vector<u32> inData(kElementCount, 0U);
    for (u32 i = 0U; i < kElementCount; ++i) {
        inData[i] = (i + 1U) * 2U;
    }

    const RhiBufferDesc inBufDesc{
        kBufferBytes, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "RgInSSBO"
    };
    const RhiBufferHandle inBuf = device.CreateBuffer(inBufDesc);
    IX_TEST_CHECK(device.UploadBufferData(inBuf, inData.data(), kBufferBytes, 0U));

    const RhiBufferDesc readbackOutDesc{
        kBufferBytes, RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "RgReadbackOut"
    };
    const RhiBufferDesc readbackCounterDesc{
        sizeof(u32), RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "RgReadbackCounter"
    };
    const RhiBufferHandle readbackOut     = device.CreateBuffer(readbackOutDesc);
    const RhiBufferHandle readbackCounter = device.CreateBuffer(readbackCounterDesc);

    const RhiTextureDesc importedColorDesc{
        kImageDim,
        kImageDim,
        1U,
        RhiFormat::RGBA16_FLOAT,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
        "RgImportedColorOut"
    };
    const RhiTextureHandle importedColor = device.CreateTexture(importedColorDesc);

    IX_TEST_CHECK(compLayout.IsValid() && compSet.IsValid() && compPipe.IsValid());
    IX_TEST_CHECK(bindlessLayout.IsValid() && bindlessSet.IsValid() && gfxPipe.IsValid());
    IX_TEST_CHECK(linearSampler.IsValid() && inBuf.IsValid() && readbackOut.IsValid() &&
                  readbackCounter.IsValid() && importedColor.IsValid());

    {
        RenderGraph graph(device);
        graph.EnableGpuTimestamps(true);

        const RgBufferHandle  rgInBuf      = graph.ImportBuffer("InSSBO", inBuf, inBufDesc);
        const RgBufferHandle  rgOutBuf     = graph.CreateBuffer("TransientOutSSBO",
                                                                RhiBufferDesc{kBufferBytes, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "RgOutSSBO"});
        const RgBufferHandle  rgCounterBuf = graph.CreateBuffer("TransientCounterSSBO",
                                                                RhiBufferDesc{sizeof(u32), RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "RgCounterSSBO"});
        const RgTextureHandle rgComputeTex = graph.CreateTexture("TransientComputeHDR",
                                                                 RhiTextureDesc{kImageDim, kImageDim, 1U, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::None, "RgCompTex"});
        const RgTextureHandle rgDeadTex    = graph.CreateTexture("TransientDeadTex",
                                                                 RhiTextureDesc{kImageDim, kImageDim, 1U, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::None, "RgDeadTex"});
        const RgTextureHandle rgOutColor   = graph.ImportTexture("ImportedColorOut",
                                                                 importedColor,
                                                                 importedColorDesc,
                                                                 RhiTextureLayout::Undefined,
                                                                 RhiTextureLayout::ShaderReadOnly);
        const RgBufferHandle  rgRbOut      = graph.ImportBuffer("ReadbackOut", readbackOut, readbackOutDesc);
        const RgBufferHandle  rgRbCounter  = graph.ImportBuffer("ReadbackCounter", readbackCounter, readbackCounterDesc);

        bool deadPassInvoked = false;

        // Pass 1 (Compute): FillBuffer counter -> explicit Transfer->Compute barrier -> Dispatch rhi_compute_test.comp
        IX_TEST_CHECK(graph.AddPass(
            "RgComputePass", RgPassType::Compute,
            [&](RgPassBuilder& b) {
                IX_TEST_CHECK(b.ReadBuffer(rgInBuf, RgBufferUsage::StorageReadCompute));
                IX_TEST_CHECK(b.WriteBuffer(rgOutBuf, RgBufferUsage::StorageWriteCompute));
                IX_TEST_CHECK(b.WriteBuffer(rgCounterBuf, RgBufferUsage::StorageReadWriteCompute));
                IX_TEST_CHECK(b.WriteTexture(rgComputeTex, RgTextureUsage::StorageWriteCompute));
            },
            [rgInBuf, rgOutBuf, rgCounterBuf, rgComputeTex, compSet, compPipe](const RgPassContext& ctx) {
                IRhiDevice&      dev = ctx.GetDevice();
                IRhiCommandList& cmd = ctx.GetCommandList();

                const RhiBufferHandle  physIn  = ctx.GetBuffer(rgInBuf);
                const RhiBufferHandle  physOut = ctx.GetBuffer(rgOutBuf);
                const RhiBufferHandle  physCnt = ctx.GetBuffer(rgCounterBuf);
                const RhiTextureHandle physTex = ctx.GetTexture(rgComputeTex);

                RhiDescriptorWrite w0{};
                w0.set = compSet; w0.binding = 0; w0.type = RhiDescriptorType::StorageBuffer; w0.buffer = physIn;
                RhiDescriptorWrite w1{};
                w1.set = compSet; w1.binding = 1; w1.type = RhiDescriptorType::StorageBuffer; w1.buffer = physOut;
                RhiDescriptorWrite w2{};
                w2.set = compSet; w2.binding = 2; w2.type = RhiDescriptorType::StorageBuffer; w2.buffer = physCnt;
                RhiDescriptorWrite w3{};
                w3.set = compSet; w3.binding = 3; w3.type = RhiDescriptorType::StorageImage; w3.texture = physTex;

                IX_TEST_CHECK(dev.UpdateDescriptorSet(w0));
                IX_TEST_CHECK(dev.UpdateDescriptorSet(w1));
                IX_TEST_CHECK(dev.UpdateDescriptorSet(w2));
                IX_TEST_CHECK(dev.UpdateDescriptorSet(w3));

                IX_TEST_CHECK(cmd.FillBuffer(physCnt, 0U, sizeof(u32), 0U));
                const RhiBufferBarrier fillToCompute{
                    physCnt,
                    0U,
                    sizeof(u32),
                    RhiPipelineStageFlags::Transfer,
                    RhiAccessFlags::TransferWrite,
                    RhiPipelineStageFlags::ComputeShader,
                    RhiAccessFlags::ShaderRead | RhiAccessFlags::ShaderWrite
                };
                IX_TEST_CHECK(cmd.BufferBarrier(std::span<const RhiBufferBarrier>(&fillToCompute, 1U)));

                IX_TEST_CHECK(cmd.BindComputePipeline(compPipe));
                IX_TEST_CHECK(cmd.BindComputeDescriptorSet(0U, compPipe, compSet));
                const ComputePushConstants pc{kElementCount, kFactor, kOffset, kImageDim};
                IX_TEST_CHECK(cmd.PushConstants(compPipe, RhiShaderStageFlags::Compute, 0U, sizeof(pc), &pc));
                IX_TEST_CHECK(cmd.Dispatch((kElementCount + 63U) / 64U, 1U, 1U));
            }));

        // Pass 2 (Dead Pass): writes to unconsumed transient texture -> must be culled.
        IX_TEST_CHECK(graph.AddPass(
            "RgDeadPass", RgPassType::Graphics,
            [&](RgPassBuilder& b) {
                IX_TEST_CHECK(b.WriteTexture(rgDeadTex, RgTextureUsage::ColorAttachment));
            },
            [deadPtr = &deadPassInvoked](const RgPassContext&) {
                *deadPtr = true;
            }));

        // Pass 3 (Graphics Offscreen): samples compute HDR texture via bindless and draws fullscreen triangle.
        IX_TEST_CHECK(graph.AddPass(
            "RgOffscreenBindlessPass", RgPassType::Graphics,
            [&](RgPassBuilder& b) {
                IX_TEST_CHECK(b.ReadTexture(rgComputeTex, RgTextureUsage::SampledFragment));
                IX_TEST_CHECK(b.WriteTexture(rgOutColor, RgTextureUsage::ColorAttachment, {},
                                             RhiLoadOp::Clear, {0.0f, 0.0f, 0.0f, 1.0f}));
            },
            [rgComputeTex, bindlessSet, linearSampler, gfxPipe](const RgPassContext& ctx) {
                IRhiDevice&      dev = ctx.GetDevice();
                IRhiCommandList& cmd = ctx.GetCommandList();

                RhiDescriptorWrite wBindless{};
                wBindless.set          = bindlessSet;
                wBindless.binding      = 0U;
                wBindless.arrayElement = 0U;
                wBindless.type         = RhiDescriptorType::CombinedImageSampler;
                wBindless.texture      = ctx.GetTexture(rgComputeTex);
                wBindless.sampler      = linearSampler;
                IX_TEST_CHECK(dev.UpdateDescriptorSet(wBindless));

                cmd.BindPipeline(gfxPipe);
                IX_TEST_CHECK(cmd.BindDescriptorSet(0U, gfxPipe, bindlessSet));
                const u32 texIndex = 0U;
                IX_TEST_CHECK(cmd.PushConstants(gfxPipe, RhiShaderStageFlags::Fragment, 0U, sizeof(u32), &texIndex));
                cmd.Draw(3U, 1U, 0U, 0U);
            }));

        // Pass 4 (Transfer): copies transient compute SSBOs to imported GpuToCpu readback buffers.
        IX_TEST_CHECK(graph.AddPass(
            "RgReadbackCopyPass", RgPassType::Transfer,
            [&](RgPassBuilder& b) {
                IX_TEST_CHECK(b.ReadBuffer(rgOutBuf, RgBufferUsage::TransferSrc));
                IX_TEST_CHECK(b.ReadBuffer(rgCounterBuf, RgBufferUsage::TransferSrc));
                IX_TEST_CHECK(b.WriteBuffer(rgRbOut, RgBufferUsage::TransferDst));
                IX_TEST_CHECK(b.WriteBuffer(rgRbCounter, RgBufferUsage::TransferDst));
            },
            [rgOutBuf, rgCounterBuf, rgRbOut, rgRbCounter](const RgPassContext& ctx) {
                IRhiCommandList& cmd = ctx.GetCommandList();
                IX_TEST_CHECK(cmd.CopyBuffer(ctx.GetBuffer(rgOutBuf), 0U,
                                             ctx.GetBuffer(rgRbOut), 0U, kBufferBytes));
                IX_TEST_CHECK(cmd.CopyBuffer(ctx.GetBuffer(rgCounterBuf), 0U,
                                             ctx.GetBuffer(rgRbCounter), 0U, sizeof(u32)));
            }));

        IX_TEST_CHECK(graph.Compile());
        const RgCompiledStats& stats = graph.GetCompiledStats();
        IX_TEST_CHECK(stats.totalPasses == 4U);
        IX_TEST_CHECK(stats.executedPasses == 3U);
        IX_TEST_CHECK(stats.culledPasses == 1U);
        IX_TEST_CHECK(stats.textureBarrierCount > 0U);
        IX_TEST_CHECK(stats.bufferBarrierCount > 0U);

        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);
        IX_TEST_CHECK(graph.Execute(*cmd, 0U));
        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        IX_TEST_CHECK(!deadPassInvoked);

        // Verify bit-exact readback against CPU reference.
        std::vector<u32> outReadback(kElementCount, 0U);
        u32 counterReadback = 0U;
        IX_TEST_CHECK(device.ReadbackBufferData(readbackOut, outReadback.data(), kBufferBytes, 0U));
        IX_TEST_CHECK(device.ReadbackBufferData(readbackCounter, &counterReadback, sizeof(u32), 0U));
        IX_TEST_CHECK(counterReadback == kElementCount);
        for (u32 i = 0U; i < kElementCount; ++i) {
            const u32 expected = inData[i] * kFactor + kOffset;
            if (outReadback[i] != expected) {
                IX_TEST_CHECK(outReadback[i] == expected);
                break;
            }
        }

        // Verify GPU timestamps for all 3 executed passes.
        std::vector<RgPassTiming> timings;
        IX_TEST_CHECK(graph.CollectGpuTimings(0U, timings));
        IX_TEST_CHECK(timings.size() == 3U);
        for (const RgPassTiming& t : timings) {
            IX_TEST_CHECK(t.valid);
            IX_TEST_CHECK(t.gpuTimeMs >= 0.0);
            IX_LOG_INFO("Tests", "RenderGraph GPU timing [%s]: %.4f ms",
                        t.passName ? t.passName : "<unnamed>", t.gpuTimeMs);
        }

        graph.Shutdown();
    }

    device.DestroyTexture(importedColor);
    device.DestroyBuffer(readbackCounter);
    device.DestroyBuffer(readbackOut);
    device.DestroyBuffer(inBuf);
    device.DestroySampler(linearSampler);
    device.DestroyPipeline(gfxPipe);
    device.DestroyDescriptorSet(bindlessSet);
    device.DestroyDescriptorSetLayout(bindlessLayout);
    device.DestroyPipeline(compPipe);
    device.DestroyDescriptorSet(compSet);
    device.DestroyDescriptorSetLayout(compLayout);
    device.DestroyShader(fragShader);
    device.DestroyShader(vertShader);
    device.DestroyShader(compShader);

    const RhiResourceStats rgFinalStats = device.GetResourceStats();
    IX_TEST_CHECK(!rgFinalStats.HasLeaks());
    IX_TEST_CHECK(rgFinalStats.allocatedGpuBytes == 0U);
}

void TestAlphaBlendWireframeAndDebugLabelsVulkan(IRhiDevice& device) {
    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.vert.spv", vertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.frag.spv", fragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertSpirv, "main", "M6AlphaVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fragSpirv, "main", "M6AlphaFS"});
    IX_TEST_CHECK(vs.IsValid());
    IX_TEST_CHECK(fs.IsValid());

    const std::array<RhiVertexBinding, 1> bindings{{
        {0, static_cast<u32>(sizeof(TestVertex)), false}
    }};
    const std::array<RhiVertexAttribute, 2> attributes{{
        {0, 0, RhiFormat::R32G32_FLOAT, 0},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(TestVertex, color))}
    }};

    RhiGraphicsPipelineDesc alphaDesc{};
    alphaDesc.vertexShader     = vs;
    alphaDesc.fragmentShader   = fs;
    alphaDesc.vertexBindings   = bindings;
    alphaDesc.vertexAttributes = attributes;
    alphaDesc.cullMode         = RhiCullMode::None;
    alphaDesc.colorFormat      = RhiFormat::BGRA8_SRGB;
    alphaDesc.blendMode        = RhiBlendMode::Alpha;
    alphaDesc.polygonMode      = RhiPolygonMode::Fill;
    alphaDesc.debugName        = "AlphaBlendPipeline";

    const RhiPipelineHandle alphaPipe = device.CreateGraphicsPipeline(alphaDesc);
    IX_TEST_CHECK(alphaPipe.IsValid());

    RhiPipelineHandle wirePipe{};
    const GpuCapabilities caps = device.GetGpuCapabilities();
    RhiGraphicsPipelineDesc wireDesc = alphaDesc;
    wireDesc.blendMode               = RhiBlendMode::None;
    wireDesc.polygonMode             = RhiPolygonMode::Line;
    wireDesc.debugName               = "WireframePipeline";
    wirePipe = device.CreateGraphicsPipeline(wireDesc);
    if (caps.supportsWireframe) {
        IX_TEST_CHECK(wirePipe.IsValid());
    } else {
        IX_TEST_CHECK(!wirePipe.IsValid());
    }

    // Exercise BeginDebugLabel / EndDebugLabel on VulkanCommandList inside & outside render pass
    const RhiTextureHandle targetTex = device.CreateTexture(RhiTextureDesc{
        64, 64, 1, RhiFormat::BGRA8_SRGB,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled,
        "DebugLabelTarget"
    });
    IX_TEST_CHECK(targetTex.IsValid());

    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    cmd->BeginDebugLabel(nullptr);
    cmd->BeginDebugLabel("VulkanM6DebugGroup", 0.2f, 0.7f, 1.0f, 1.0f);

    RhiRenderPassBeginDesc rp{};
    rp.colorAttachmentCount           = 1U;
    rp.colorAttachments[0].texture    = targetTex;
    rp.colorAttachments[0].loadOp     = RhiLoadOp::Clear;
    rp.colorAttachments[0].storeOp    = RhiStoreOp::Store;
    rp.colorAttachments[0].clearColor = RhiClearColor{0.1f, 0.1f, 0.1f, 1.0f};
    rp.renderWidth                    = 64U;
    rp.renderHeight                   = 64U;
    cmd->BeginRenderPass(rp);
    cmd->BeginDebugLabel("AlphaSubLabel", 0.9f, 0.4f, 0.8f, 1.0f);
    cmd->BindPipeline(alphaPipe);
    if (wirePipe.IsValid()) {
        cmd->BindPipeline(wirePipe);
    }
    cmd->EndDebugLabel();
    cmd->EndRenderPass();
    cmd->EndDebugLabel();
    cmd->EndDebugLabel(); // Extra close must be safe no-op

    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
    device.WaitIdle();

    device.DestroyTexture(targetTex);
    if (wirePipe.IsValid()) {
        device.DestroyPipeline(wirePipe);
    }
    device.DestroyPipeline(alphaPipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);

    const RhiResourceStats finalStats = device.GetResourceStats();
    IX_TEST_CHECK(!finalStats.HasLeaks());
    IX_TEST_CHECK(finalStats.allocatedGpuBytes == 0U);
}

void TestCompressedTexturesAndMultiMipUploadVulkan(IRhiDevice& device) {
    const GpuCapabilities gpu = device.GetGpuCapabilities();

    // 1. Multi-mip RGBA8_SRGB (16x16, 5 mips) via UploadTextureMipData
    {
        RhiTextureDesc rgbaDesc{};
        rgbaDesc.width     = 16U;
        rgbaDesc.height    = 16U;
        rgbaDesc.mipLevels = 5U;
        rgbaDesc.format    = RhiFormat::RGBA8_SRGB;
        rgbaDesc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
        rgbaDesc.debugName = "VkMultiMipRgba";

        const RhiTextureHandle tex = device.CreateTexture(rgbaDesc);
        IX_TEST_CHECK(tex.IsValid());
        for (u32 m = 0U; m < 5U; ++m) {
            const u32   mw  = (16U >> m) > 0U ? (16U >> m) : 1U;
            const usize sz  = ComputeTextureMipSizeBytes(RhiFormat::RGBA8_SRGB, mw, mw);
            std::vector<u8> pixels(sz, static_cast<u8>(40U + m * 30U));
            IX_TEST_CHECK(device.UploadTextureMipData(tex, m, 0U, pixels.data(), pixels.size()));
        }
        // Invalid byte size must be rejected cleanly
        const std::array<u8, 4> badData{0U, 0U, 0U, 0U};
        IX_TEST_CHECK(!device.UploadTextureMipData(tex, 0U, 0U, badData.data(), badData.size()));
        device.WaitIdle();
        device.DestroyTexture(tex);
    }

    // 2. Multi-mip BC7_SRGB (16x16, 5 mips) when GPU supports textureCompressionBC
    if (gpu.supportsBcCompression) {
        RhiTextureDesc bc7Desc{};
        bc7Desc.width     = 16U;
        bc7Desc.height    = 16U;
        bc7Desc.mipLevels = 5U;
        bc7Desc.format    = RhiFormat::BC7_SRGB;
        bc7Desc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
        bc7Desc.debugName = "VkMultiMipBc7";

        const RhiTextureHandle bc7Tex = device.CreateTexture(bc7Desc);
        IX_TEST_CHECK(bc7Tex.IsValid());
        for (u32 m = 0U; m < 5U; ++m) {
            const u32   mw = (16U >> m) > 0U ? (16U >> m) : 1U;
            const usize sz = ComputeTextureMipSizeBytes(RhiFormat::BC7_SRGB, mw, mw);
            std::vector<u8> blocks(sz, 0U);
            IX_TEST_CHECK(device.UploadTextureMipData(bc7Tex, m, 0U, blocks.data(), blocks.size()));
        }
        device.WaitIdle();
        device.DestroyTexture(bc7Tex);
    }

    // 3. Clean rejection without Validation Layer errors when requesting ASTC on desktop GPU lacking ASTC LDR
    if (!gpu.supportsAstcLdr) {
        RhiTextureDesc astcDesc{};
        astcDesc.width     = 16U;
        astcDesc.height    = 16U;
        astcDesc.mipLevels = 1U;
        astcDesc.format    = RhiFormat::ASTC_6x6_SRGB;
        astcDesc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
        astcDesc.debugName = "VkUnsupportedAstc";

        const RhiTextureHandle astcTex = device.CreateTexture(astcDesc);
        IX_TEST_CHECK(!astcTex.IsValid());
    }

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestMeshShaderPipelineVulkan(IRhiDevice& device) {
    const GpuCapabilities gpu = device.GetGpuCapabilities();
    if (!gpu.supportsMeshShaders) {
        IX_LOG_INFO("Tests", "TestMeshShaderPipelineVulkan: GPU does not support VK_EXT_mesh_shader; validating clean rejection.");
        RhiMeshPipelineDesc emptyDesc{};
        IX_TEST_CHECK(!device.CreateMeshPipeline(emptyDesc).IsValid());
        return;
    }

    const std::filesystem::path renderShaderDir =
        std::filesystem::path(IXION_TEST_SHADER_DIR).parent_path().parent_path() / "Engine" / "Render" / "Shaders";

    std::vector<u32> taskSpirv{};
    std::vector<u32> meshSpirv{};
    std::vector<u32> depthMeshSpirv{};
    std::vector<u32> vertSpirv{};
    IX_TEST_CHECK(LoadSpirvFile((renderShaderDir / "meshlet_opportunistic.task.spv").string(), taskSpirv));
    IX_TEST_CHECK(LoadSpirvFile((renderShaderDir / "meshlet_opportunistic.mesh.spv").string(), meshSpirv));
    IX_TEST_CHECK(LoadSpirvFile((renderShaderDir / "meshlet_depth.mesh.spv").string(), depthMeshSpirv));
    IX_TEST_CHECK(LoadSpirvFile(std::string(IXION_TEST_SHADER_DIR) + "/rhi_test.vert.spv", vertSpirv));
    if (taskSpirv.empty() || meshSpirv.empty() || depthMeshSpirv.empty() || vertSpirv.empty()) {
        return;
    }

    const RhiShaderHandle ts  = device.CreateShader(RhiShaderDesc{RhiShaderStage::Task, taskSpirv, "main", "VkTestTask"});
    const RhiShaderHandle ms  = device.CreateShader(RhiShaderDesc{RhiShaderStage::Mesh, meshSpirv, "main", "VkTestMesh"});
    const RhiShaderHandle dms = device.CreateShader(RhiShaderDesc{RhiShaderStage::Mesh, depthMeshSpirv, "main", "VkTestDepthMesh"});
    const RhiShaderHandle vs  = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertSpirv, "main", "VkTestVert"});
    IX_TEST_CHECK(ts.IsValid() && ms.IsValid() && dms.IsValid() && vs.IsValid());

    RhiDescriptorSetLayoutDesc set0Desc{};
    set0Desc.bindingCount = 10U;
    set0Desc.bindings[0]  = RhiDescriptorBinding{
        0U, RhiDescriptorType::UniformBuffer, 1U,
        RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh | RhiShaderStageFlags::Fragment
    };
    set0Desc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::UniformBuffer, 1U, RhiShaderStageFlags::Fragment};
    set0Desc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    set0Desc.bindings[3]  = RhiDescriptorBinding{3U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    set0Desc.bindings[4]  = RhiDescriptorBinding{4U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Fragment};
    set0Desc.bindings[5]  = RhiDescriptorBinding{
        5U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh
    };
    set0Desc.bindings[6]  = RhiDescriptorBinding{6U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Mesh};
    set0Desc.bindings[7]  = RhiDescriptorBinding{
        7U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh
    };
    set0Desc.bindings[8]  = RhiDescriptorBinding{8U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Mesh};
    set0Desc.bindings[9]  = RhiDescriptorBinding{9U, RhiDescriptorType::StorageBuffer, 1U, RhiShaderStageFlags::Mesh};
    const RhiDescriptorSetLayoutHandle set0Layout = device.CreateDescriptorSetLayout(set0Desc);
    IX_TEST_CHECK(set0Layout.IsValid());

    const std::array<RhiDescriptorSetLayoutHandle, 1> layouts{set0Layout};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        {RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh, 0U, 16U}
    }};

    // 1. Valid depth-only mesh pipeline (task + meshlet_depth.mesh)
    RhiMeshPipelineDesc depthPipeDesc{};
    depthPipeDesc.taskShader           = ts;
    depthPipeDesc.meshShader           = dms;
    depthPipeDesc.descriptorSetLayouts = layouts;
    depthPipeDesc.pushConstantRanges   = pushRanges;
    depthPipeDesc.cullMode             = RhiCullMode::Back;
    depthPipeDesc.frontFace            = RhiFrontFace::CounterClockwise;
    depthPipeDesc.colorFormat          = RhiFormat::Unknown;
    depthPipeDesc.depthFormat          = RhiFormat::D32_FLOAT;
    depthPipeDesc.depthTestEnable      = true;
    depthPipeDesc.depthWriteEnable     = true;
    depthPipeDesc.depthCompareOp       = RhiCompareOp::Less;
    depthPipeDesc.debugName            = "VkTestDepthMeshPipeline";
    const RhiPipelineHandle depthPipe  = device.CreateMeshPipeline(depthPipeDesc);
    IX_TEST_CHECK(depthPipe.IsValid());

    // 2. Clean rejections for mismatched shader stages
    {
        RhiMeshPipelineDesc bad = depthPipeDesc;
        bad.meshShader          = vs; // Vertex instead of Mesh
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());

        bad            = depthPipeDesc;
        bad.taskShader = vs; // Vertex instead of Task
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());

        bad            = depthPipeDesc;
        bad.meshShader = {};
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());
    }

    device.WaitIdle();
    device.DestroyPipeline(depthPipe);
    device.DestroyDescriptorSetLayout(set0Layout);
    device.DestroyShader(vs);
    device.DestroyShader(dms);
    device.DestroyShader(ms);
    device.DestroyShader(ts);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestTextureReadbackVulkan(IRhiDevice& device) {
    constexpr u32 kW = 16U;
    constexpr u32 kH = 16U;
    constexpr usize kBytes = static_cast<usize>(kW) * static_cast<usize>(kH) * 4U;

    std::vector<u8> srcPixels(kBytes, 0U);
    for (u32 y = 0U; y < kH; ++y) {
        for (u32 x = 0U; x < kW; ++x) {
            const usize i = (static_cast<usize>(y) * kW + x) * 4U;
            srcPixels[i + 0U] = static_cast<u8>((x * 13U + y * 5U + 17U) & 0xFFU);
            srcPixels[i + 1U] = static_cast<u8>((y * 17U + 3U) & 0xFFU);
            srcPixels[i + 2U] = static_cast<u8>(((x ^ y) * 11U + 29U) & 0xFFU);
            srcPixels[i + 3U] = 255U;
        }
    }

    const RhiTextureHandle tex = device.CreateTexture(RhiTextureDesc{
        kW, kH, 1U, RhiFormat::RGBA8_UNORM,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst | RhiTextureUsage::TransferSrc,
        "VkReadbackPatternTex"
    });
    const RhiTextureHandle noTransferSrcTex = device.CreateTexture(RhiTextureDesc{
        kW, kH, 1U, RhiFormat::RGBA8_UNORM,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst,
        "VkReadbackNoSrcTex"
    });
    IX_TEST_CHECK(tex.IsValid() && noTransferSrcTex.IsValid());

    IX_TEST_CHECK(device.UploadTextureData(tex, srcPixels.data(), srcPixels.size(), kW, kH, RhiFormat::RGBA8_UNORM));
    IX_TEST_CHECK(device.UploadTextureData(noTransferSrcTex, srcPixels.data(), srcPixels.size(), kW, kH, RhiFormat::RGBA8_UNORM));

    std::vector<u8> readbackPixels(kBytes, 0U);
    IX_TEST_CHECK(device.ReadbackTextureData(tex, readbackPixels.data(), readbackPixels.size(), RhiTextureLayout::ShaderReadOnly));
    IX_TEST_CHECK(std::memcmp(srcPixels.data(), readbackPixels.data(), kBytes) == 0);

    // Negative rejections
    IX_TEST_CHECK(!device.ReadbackTextureData(noTransferSrcTex, readbackPixels.data(), readbackPixels.size(), RhiTextureLayout::ShaderReadOnly));
    IX_TEST_CHECK(!device.ReadbackTextureData(tex, readbackPixels.data(), kBytes - 4U, RhiTextureLayout::ShaderReadOnly));
    IX_TEST_CHECK(!device.ReadbackTextureData(tex, nullptr, kBytes, RhiTextureLayout::ShaderReadOnly));

    device.WaitIdle();
    device.DestroyTexture(noTransferSrcTex);
    device.DestroyTexture(tex);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestR32FloatAndIndirectDrawVulkan(IRhiDevice& device) {
    const GpuCapabilities gpu = device.GetGpuCapabilities();

    // 1. R32_FLOAT multi-mip texture + bit-exact ReadbackTextureData + per-mip Hi-Z descriptor views
    constexpr u32   kHizW   = 16U;
    constexpr u32   kHizH   = 16U;
    constexpr usize kHizPx  = static_cast<usize>(kHizW) * static_cast<usize>(kHizH);
    constexpr usize kHizBytes = kHizPx * sizeof(f32);

    std::vector<f32> srcDepth(kHizPx, 0.0f);
    for (usize i = 0U; i < kHizPx; ++i) {
        srcDepth[i] = 0.125f + (0.875f * static_cast<f32>(i)) / static_cast<f32>(kHizPx - 1U);
    }

    RhiTextureDesc hizDesc{};
    hizDesc.width     = kHizW;
    hizDesc.height    = kHizH;
    hizDesc.mipLevels = 4U;
    hizDesc.format    = RhiFormat::R32_FLOAT;
    hizDesc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::Storage |
                        RhiTextureUsage::TransferDst | RhiTextureUsage::TransferSrc;
    hizDesc.debugName = "VkHiZR32Float";
    const RhiTextureHandle hizTex = device.CreateTexture(hizDesc);
    IX_TEST_CHECK(hizTex.IsValid());

    IX_TEST_CHECK(device.UploadTextureData(hizTex, srcDepth.data(), kHizBytes, kHizW, kHizH, RhiFormat::R32_FLOAT));
    std::vector<f32> readbackDepth(kHizPx, 0.0f);
    IX_TEST_CHECK(device.ReadbackTextureData(hizTex, readbackDepth.data(), kHizBytes, RhiTextureLayout::ShaderReadOnly));
    IX_TEST_CHECK(std::memcmp(srcDepth.data(), readbackDepth.data(), kHizBytes) == 0);

    // 2. Depth D32_FLOAT (DepthStencil | Sampled) + R32_FLOAT per-mip views in CombinedImageSampler / StorageImage
    const RhiTextureHandle depthTex = device.CreateTexture(RhiTextureDesc{
        64U, 64U, 1U, RhiFormat::D32_FLOAT,
        RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled,
        "VkHiZSceneDepth"
    });
    RhiSamplerDesc nearestSamplerDesc{};
    nearestSamplerDesc.minFilter = RhiFilterMode::Nearest;
    nearestSamplerDesc.magFilter = RhiFilterMode::Nearest;
    nearestSamplerDesc.addressU  = RhiAddressMode::ClampToEdge;
    nearestSamplerDesc.addressV  = RhiAddressMode::ClampToEdge;
    nearestSamplerDesc.addressW  = RhiAddressMode::ClampToEdge;
    const RhiSamplerHandle nearestSampler = device.CreateSampler(nearestSamplerDesc);
    IX_TEST_CHECK(depthTex.IsValid() && nearestSampler.IsValid());

    RhiDescriptorSetLayoutDesc hizLayoutDesc{};
    hizLayoutDesc.bindingCount = 3U;
    hizLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    hizLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    hizLayoutDesc.bindings[2]  = RhiDescriptorBinding{2U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    hizLayoutDesc.debugName    = "VkHiZDescLayout";
    const RhiDescriptorSetLayoutHandle hizLayout = device.CreateDescriptorSetLayout(hizLayoutDesc);
    const RhiDescriptorSetHandle       hizSet    = device.CreateDescriptorSet(hizLayout);
    IX_TEST_CHECK(hizLayout.IsValid() && hizSet.IsValid());

    {
        // Depth D32_FLOAT as CombinedImageSampler (VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL + DEPTH aspect)
        RhiDescriptorWrite wDepth{};
        wDepth.set           = hizSet;
        wDepth.binding       = 0U;
        wDepth.type          = RhiDescriptorType::CombinedImageSampler;
        wDepth.texture       = depthTex;
        wDepth.sampler       = nearestSampler;
        wDepth.mipLevel      = 0U;
        wDepth.mipLevelCount = 1U;
        IX_TEST_CHECK(device.UpdateDescriptorSet(wDepth));

        // R32_FLOAT mip 0 (1 mip) as CombinedImageSampler
        RhiDescriptorWrite wMip0{};
        wMip0.set           = hizSet;
        wMip0.binding       = 1U;
        wMip0.type          = RhiDescriptorType::CombinedImageSampler;
        wMip0.texture       = hizTex;
        wMip0.sampler       = nearestSampler;
        wMip0.mipLevel      = 0U;
        wMip0.mipLevelCount = 1U;
        IX_TEST_CHECK(device.UpdateDescriptorSet(wMip0));

        // R32_FLOAT mip 1 (1 mip) as StorageImage
        RhiDescriptorWrite wMip1{};
        wMip1.set           = hizSet;
        wMip1.binding       = 2U;
        wMip1.type          = RhiDescriptorType::StorageImage;
        wMip1.texture       = hizTex;
        wMip1.mipLevel      = 1U;
        wMip1.mipLevelCount = 1U;
        IX_TEST_CHECK(device.UpdateDescriptorSet(wMip1));
    }

    // 3. Real GPU rendering via FillBuffer + BufferBarrier + DrawIndexedIndirect & DrawIndexedIndirectCount
    constexpr u32   kRtW     = 64U;
    constexpr u32   kRtH     = 64U;
    constexpr usize kRtBytes = static_cast<usize>(kRtW) * static_cast<usize>(kRtH) * 4U;

    std::vector<u32> vertSpirv{};
    std::vector<u32> fragSpirv{};
    const std::string shaderDir = IXION_TEST_SHADER_DIR;
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.vert.spv", vertSpirv));
    IX_TEST_CHECK(LoadSpirvFile(shaderDir + "/rhi_test.frag.spv", fragSpirv));

    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, vertSpirv, "main", "IndVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fragSpirv, "main", "IndFS"});
    IX_TEST_CHECK(vs.IsValid() && fs.IsValid());

    const std::array<RhiVertexBinding, 1> vBindings{{{0U, static_cast<u32>(sizeof(TestVertex)), false}}};
    const std::array<RhiVertexAttribute, 2> vAttrs{{
        {0U, 0U, RhiFormat::R32G32_FLOAT, 0U},
        {1U, 0U, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(TestVertex, color))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader     = vs;
    pipeDesc.fragmentShader   = fs;
    pipeDesc.vertexBindings   = vBindings;
    pipeDesc.vertexAttributes = vAttrs;
    pipeDesc.topology         = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode         = RhiCullMode::None;
    pipeDesc.colorFormat      = RhiFormat::RGBA8_UNORM;
    pipeDesc.depthFormat      = RhiFormat::Unknown;
    pipeDesc.debugName        = "VkIndirectTrianglePipe";
    const RhiPipelineHandle pipe = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipe.IsValid());

    const RhiTextureHandle targetTex = device.CreateTexture(RhiTextureDesc{
        kRtW, kRtH, 1U, RhiFormat::RGBA8_UNORM,
        RhiTextureUsage::ColorAttachment | RhiTextureUsage::TransferSrc,
        "VkIndirectTarget"
    });
    IX_TEST_CHECK(targetTex.IsValid());

    const std::array<TestVertex, 3> triVerts{{
        {{ 0.0f, -0.75f}, {1.0f, 0.2f, 0.2f}},
        {{-0.75f,  0.75f}, {0.2f, 1.0f, 0.2f}},
        {{ 0.75f,  0.75f}, {0.2f, 0.4f, 1.0f}}
    }};
    const std::array<u32, 3> triIndices{0U, 1U, 2U};
    const std::array<RhiDrawIndexedIndirectCommand, 2> indirectCmds{{
        {3U, 1U, 0U, 0, 0U},
        {3U, 0U, 0U, 0, 0U}
    }};

    const RhiBufferHandle vb = device.CreateBuffer(RhiBufferDesc{
        sizeof(triVerts), RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "VkIndVB"
    });
    const RhiBufferHandle ib = device.CreateBuffer(RhiBufferDesc{
        sizeof(triIndices), RhiBufferUsage::Index | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "VkIndIB"
    });
    const RhiBufferHandle indirectBuf = device.CreateBuffer(RhiBufferDesc{
        sizeof(indirectCmds), RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "VkIndCmdBuf"
    });
    const RhiBufferHandle countBuf = device.CreateBuffer(RhiBufferDesc{
        sizeof(u32), RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "VkIndCountBuf"
    });
    const RhiBufferHandle nonIndirectBuf = device.CreateBuffer(RhiBufferDesc{
        64U, RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "VkNonIndirectBuf"
    });
    IX_TEST_CHECK(vb.IsValid() && ib.IsValid() && indirectBuf.IsValid() && countBuf.IsValid() && nonIndirectBuf.IsValid());

    IX_TEST_CHECK(device.UploadBufferData(vb, triVerts.data(), sizeof(triVerts), 0U));
    IX_TEST_CHECK(device.UploadBufferData(ib, triIndices.data(), sizeof(triIndices), 0U));
    IX_TEST_CHECK(device.UploadBufferData(indirectBuf, indirectCmds.data(), sizeof(indirectCmds), 0U));

    auto countLitPixels = [](const std::vector<u8>& pixels) noexcept -> u32 {
        u32 lit = 0U;
        for (usize i = 0U; i + 3U < pixels.size(); i += 4U) {
            if (pixels[i + 0U] > 10U || pixels[i + 1U] > 10U || pixels[i + 2U] > 10U) {
                ++lit;
            }
        }
        return lit;
    };

    // Pass A: DrawIndexedIndirect (drawCount = 2)
    std::vector<u8> pixelsIndirect(kRtBytes, 0U);
    {
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);

        RhiRenderPassBeginDesc rp{};
        rp.colorAttachmentCount           = 1U;
        rp.colorAttachments[0].texture    = targetTex;
        rp.colorAttachments[0].loadOp     = RhiLoadOp::Clear;
        rp.colorAttachments[0].storeOp    = RhiStoreOp::Store;
        rp.colorAttachments[0].clearColor = RhiClearColor{0.0f, 0.0f, 0.0f, 1.0f};
        rp.renderWidth                    = kRtW;
        rp.renderHeight                   = kRtH;

        cmd->BeginRenderPass(rp);
        cmd->SetViewport(RhiViewport{0.0f, 0.0f, static_cast<f32>(kRtW), static_cast<f32>(kRtH), 0.0f, 1.0f});
        cmd->SetScissor(RhiRect2D{0, 0, kRtW, kRtH});
        cmd->BindPipeline(pipe);
        cmd->BindVertexBuffer(0U, vb, 0U);
        cmd->BindIndexBuffer(ib, 0U, false);

        // Guard checks must reject invalid indirect calls without emitting invalid Vulkan commands
        cmd->DrawIndexedIndirect(nonIndirectBuf, 0U, 1U);
        cmd->DrawIndexedIndirect(indirectBuf, 2U, 1U);
        cmd->DrawIndexedIndirect(indirectBuf, 0U, 4U);

        cmd->DrawIndexedIndirect(indirectBuf, 0U, 2U);
        cmd->EndRenderPass();

        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        IX_TEST_CHECK(device.ReadbackTextureData(
            targetTex, pixelsIndirect.data(), pixelsIndirect.size(), RhiTextureLayout::ColorAttachment));
        const u32 litA = countLitPixels(pixelsIndirect);
        IX_TEST_CHECK(litA > 100U);
    }

    // Pass B: FillBuffer(countBuf = 1) -> BufferBarrier -> DrawIndexedIndirectCount (maxDrawCount = 2)
    if (gpu.supportsDrawIndirectCount) {
        std::vector<u8> pixelsIndirectCount(kRtBytes, 0U);
        IRhiCommandList* cmd = device.BeginCommandList();
        IX_TEST_CHECK(cmd != nullptr);

        IX_TEST_CHECK(cmd->FillBuffer(countBuf, 0U, sizeof(u32), 1U));
        const RhiBufferBarrier countBarrier{
            countBuf,
            0U,
            sizeof(u32),
            RhiPipelineStageFlags::Transfer,
            RhiAccessFlags::TransferWrite,
            RhiPipelineStageFlags::DrawIndirect,
            RhiAccessFlags::IndirectCommandRead
        };
        IX_TEST_CHECK(cmd->BufferBarrier(std::span<const RhiBufferBarrier>(&countBarrier, 1U)));

        RhiRenderPassBeginDesc rp{};
        rp.colorAttachmentCount           = 1U;
        rp.colorAttachments[0].texture    = targetTex;
        rp.colorAttachments[0].loadOp     = RhiLoadOp::Clear;
        rp.colorAttachments[0].storeOp    = RhiStoreOp::Store;
        rp.colorAttachments[0].clearColor = RhiClearColor{0.0f, 0.0f, 0.0f, 1.0f};
        rp.renderWidth                    = kRtW;
        rp.renderHeight                   = kRtH;

        cmd->BeginRenderPass(rp);
        cmd->SetViewport(RhiViewport{0.0f, 0.0f, static_cast<f32>(kRtW), static_cast<f32>(kRtH), 0.0f, 1.0f});
        cmd->SetScissor(RhiRect2D{0, 0, kRtW, kRtH});
        cmd->BindPipeline(pipe);
        cmd->BindVertexBuffer(0U, vb, 0U);
        cmd->BindIndexBuffer(ib, 0U, false);

        cmd->DrawIndexedIndirectCount(indirectBuf, 0U, countBuf, 0U, 2U);
        cmd->EndRenderPass();

        IX_TEST_CHECK(cmd->End());
        IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));
        device.WaitIdle();

        IX_TEST_CHECK(device.ReadbackTextureData(
            targetTex, pixelsIndirectCount.data(), pixelsIndirectCount.size(), RhiTextureLayout::ColorAttachment));
        const u32 litB = countLitPixels(pixelsIndirectCount);
        IX_TEST_CHECK(litB > 100U);
        IX_TEST_CHECK(std::memcmp(pixelsIndirect.data(), pixelsIndirectCount.data(), kRtBytes) == 0);
    }

    device.WaitIdle();
    device.DestroyBuffer(nonIndirectBuf);
    device.DestroyBuffer(countBuf);
    device.DestroyBuffer(indirectBuf);
    device.DestroyBuffer(ib);
    device.DestroyBuffer(vb);
    device.DestroyTexture(targetTex);
    device.DestroyPipeline(pipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyDescriptorSet(hizSet);
    device.DestroyDescriptorSetLayout(hizLayout);
    device.DestroySampler(nearestSampler);
    device.DestroyTexture(depthTex);
    device.DestroyTexture(hizTex);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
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
        IX_TEST_CHECK(gpu.supportsTimestampQueries);
        IX_TEST_CHECK(gpu.timestampPeriodNs > 0.0f);
        IX_TEST_CHECK(gpu.supportsBindless);
        IX_TEST_CHECK(gpu.maxBindlessTextures > 0U);

        TestBuffersVmaAndUploads(*device);
        TestTexturesShadersAndPipeline(*device);
        TestSamplersTextureUploadDescriptorsAndPushConstants(*device);
        TestPerFrameUboDescriptorPattern(*device);
        TestPbrPipelineAndMaterialBindings(*device);
        TestComputeBarriersTransfersReadbackAndTimestamps(*device);
        TestOffscreenPassesDepthOnlyBindlessAndInvalidation(*device);
        TestRenderGraphEndToEndVulkan(*device);
        TestAlphaBlendWireframeAndDebugLabelsVulkan(*device);
        TestCompressedTexturesAndMultiMipUploadVulkan(*device);
        TestMeshShaderPipelineVulkan(*device);
        TestTextureReadbackVulkan(*device);
        TestR32FloatAndIndirectDrawVulkan(*device);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RHI VULKAN TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RHI VULKAN TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}