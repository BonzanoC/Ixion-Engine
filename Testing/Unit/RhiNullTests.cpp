#include "ixion/core/Log.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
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

void TestHandleLifecycleAndStaleProtection(IRhiDevice& device) {
    // Reject invalid buffer descriptors
    IX_TEST_CHECK(!device.CreateBuffer(RhiBufferDesc{0, RhiBufferUsage::Vertex, RhiMemoryUsage::GpuOnly, "Zero"}).IsValid());
    IX_TEST_CHECK(!device.CreateBuffer(RhiBufferDesc{64, RhiBufferUsage::None, RhiMemoryUsage::GpuOnly, "NoUsage"}).IsValid());

    const RhiBufferDesc validDesc{256, RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "VertBuf"};
    const RhiBufferHandle h1 = device.CreateBuffer(validDesc);
    IX_TEST_CHECK(h1.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 1);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 256);

    const std::array<u8, 64> payload{};
    IX_TEST_CHECK(device.UploadBufferData(h1, payload.data(), payload.size(), 0));
    IX_TEST_CHECK(device.UploadBufferData(h1, payload.data(), payload.size(), 192));
    IX_TEST_CHECK(!device.UploadBufferData(h1, payload.data(), payload.size(), 200)); // Out of bounds

    device.DestroyBuffer(h1);
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 0);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);

    // Stale handle must be rejected cleanly
    IX_TEST_CHECK(!device.UploadBufferData(h1, payload.data(), payload.size(), 0));

    // Reusing the freed slot must increment generation so h2 != h1
    const RhiBufferHandle h2 = device.CreateBuffer(validDesc);
    IX_TEST_CHECK(h2.IsValid());
    IX_TEST_CHECK(h2.index == h1.index);
    IX_TEST_CHECK(h2.generation != h1.generation);
    IX_TEST_CHECK(h2 != h1);

    // Destroying stale h1 must NOT destroy h2
    device.DestroyBuffer(h1);
    IX_TEST_CHECK(device.GetResourceStats().liveBuffers == 1);

    device.DestroyBuffer(h2);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
}

void TestShadersTexturesPipelinesAndCommands(IRhiDevice& device) {
    // Invalid texture & invalid SPIR-V rejected
    IX_TEST_CHECK(!device.CreateTexture(RhiTextureDesc{0, 64, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled, nullptr}).IsValid());
    const std::array<u32, 2> badSpirv{0xDEADBEEFU, 0U};
    IX_TEST_CHECK(!device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, badSpirv, "main", "BadVS"}).IsValid());

    const std::array<u32, 4> fakeValidSpirv{kSpirvMagicNumber, 0x00010300U, 0U, 0U};
    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, fakeValidSpirv, "main", "VS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fakeValidSpirv, "main", "FS"});
    IX_TEST_CHECK(vs.IsValid());
    IX_TEST_CHECK(fs.IsValid());

    const RhiTextureHandle tex = device.CreateTexture(RhiTextureDesc{128, 128, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled, "Tex"});
    IX_TEST_CHECK(tex.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 128ULL * 128ULL * 4ULL);

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader   = vs;
    pipeDesc.fragmentShader = fs;
    pipeDesc.colorFormat    = RhiFormat::BGRA8_SRGB;
    const RhiPipelineHandle pipe = device.CreateGraphicsPipeline(pipeDesc);
    IX_TEST_CHECK(pipe.IsValid());

    const RhiBufferHandle vb = device.CreateBuffer(RhiBufferDesc{128, RhiBufferUsage::Vertex, RhiMemoryUsage::GpuOnly, "TriVB"});
    IX_TEST_CHECK(vb.IsValid());

    // Headless swapchain + command list cycle
    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle.backend = WsiBackend::Headless;
    scDesc.width                = 800;
    scDesc.height               = 600;
    auto swapchain = device.CreateSwapchain(scDesc);
    IX_TEST_CHECK(swapchain != nullptr);
    IX_TEST_CHECK(swapchain->GetImageCount() == 3);

    u32 imageIndex = 0;
    IX_TEST_CHECK(swapchain->AcquireNextImage(imageIndex) == RhiResult::Success);

    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    RhiRenderPassBeginDesc rp{};
    rp.swapchain           = swapchain.get();
    rp.swapchainImageIndex = imageIndex;
    cmd->BeginRenderPass(rp);
    cmd->SetViewport(RhiViewport{0.0f, 0.0f, 800.0f, 600.0f, 0.0f, 1.0f});
    cmd->SetScissor(RhiRect2D{0, 0, 800, 600});
    cmd->BindPipeline(pipe);
    cmd->BindVertexBuffer(0, vb, 0);
    cmd->Draw(3, 1, 0, 0);
    cmd->EndRenderPass();
    IX_TEST_CHECK(cmd->End());

    IX_TEST_CHECK(device.SubmitCommandList(cmd, swapchain.get(), imageIndex));
    IX_TEST_CHECK(swapchain->Present(imageIndex) == RhiResult::Success);

    // Minimized and resize handling
    IX_TEST_CHECK(swapchain->Resize(0, 0) == RhiResult::Minimized);
    IX_TEST_CHECK(swapchain->AcquireNextImage(imageIndex) == RhiResult::Minimized);
    IX_TEST_CHECK(swapchain->Resize(1280, 720) == RhiResult::Success);
    IX_TEST_CHECK(swapchain->GetWidth() == 1280 && swapchain->GetHeight() == 720);

    device.WaitIdle();
    device.DestroyBuffer(vb);
    device.DestroyPipeline(pipe);
    device.DestroyTexture(tex);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
}

void TestAbiLayoutAndDepthDefaults() {
    static_assert(sizeof(RhiSamplerHandle) == 8 && alignof(RhiSamplerHandle) == 4);
    static_assert(sizeof(RhiDescriptorSetLayoutHandle) == 8 && alignof(RhiDescriptorSetLayoutHandle) == 4);
    static_assert(sizeof(RhiDescriptorSetHandle) == 8 && alignof(RhiDescriptorSetHandle) == 4);

    const RhiDepthAttachmentDesc depth{};
    IX_TEST_CHECK(!depth.enableDepth);
    IX_TEST_CHECK(depth.depthLoadOp == RhiLoadOp::Clear);
    IX_TEST_CHECK(depth.depthStoreOp == RhiStoreOp::DontCare);
    IX_TEST_CHECK(depth.clearDepth == 1.0f);

    const RhiRenderPassBeginDesc rp{};
    IX_TEST_CHECK(!rp.depth.enableDepth);
    IX_TEST_CHECK(rp.depth.depthLoadOp == RhiLoadOp::Clear);
    IX_TEST_CHECK(rp.depth.depthStoreOp == RhiStoreOp::DontCare);
    IX_TEST_CHECK(rp.depth.clearDepth == 1.0f);
}

void TestSamplersAndTextureUpload(IRhiDevice& device) {
    // Reject invalid sampler anisotropy values
    RhiSamplerDesc badSampler{};
    badSampler.maxAnisotropy = -1.0f;
    IX_TEST_CHECK(!device.CreateSampler(badSampler).IsValid());

    badSampler.maxAnisotropy = std::numeric_limits<f32>::quiet_NaN();
    IX_TEST_CHECK(!device.CreateSampler(badSampler).IsValid());

    badSampler.maxAnisotropy = std::numeric_limits<f32>::infinity();
    IX_TEST_CHECK(!device.CreateSampler(badSampler).IsValid());

    // Valid sampler lifecycle & stale handle protection
    RhiSamplerDesc validSampler{};
    validSampler.minFilter     = RhiFilterMode::Linear;
    validSampler.magFilter     = RhiFilterMode::Nearest;
    validSampler.addressU      = RhiAddressMode::Repeat;
    validSampler.addressV      = RhiAddressMode::ClampToEdge;
    validSampler.addressW      = RhiAddressMode::ClampToEdge;
    validSampler.maxAnisotropy = 0.0f;
    validSampler.debugName     = "DefaultSampler";

    const RhiSamplerHandle s1 = device.CreateSampler(validSampler);
    IX_TEST_CHECK(s1.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 1);
    IX_TEST_CHECK(device.GetResourceStats().HasLeaks());
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);

    device.DestroySampler(s1);
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 0);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());

    validSampler.maxAnisotropy = 8.0f;
    const RhiSamplerHandle s2 = device.CreateSampler(validSampler);
    IX_TEST_CHECK(s2.IsValid());
    IX_TEST_CHECK(s2.index == s1.index);
    IX_TEST_CHECK(s2.generation != s1.generation);
    IX_TEST_CHECK(s2 != s1);

    // Destroying stale s1 must NOT destroy s2
    device.DestroySampler(s1);
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 1);
    device.DestroySampler(s2);
    IX_TEST_CHECK(device.GetResourceStats().liveSamplers == 0);

    // UploadTextureData (mip 0) validation & no double-counting of estimated GPU bytes
    const RhiTextureHandle texUploadable = device.CreateTexture(RhiTextureDesc{
        8, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "UploadTex"
    });
    const RhiTextureHandle texNoTransfer = device.CreateTexture(RhiTextureDesc{
        8, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled, "NoTransferTex"
    });
    const RhiTextureHandle texDepth = device.CreateTexture(RhiTextureDesc{
        8, 4, 1, RhiFormat::D32_FLOAT, RhiTextureUsage::DepthStencil | RhiTextureUsage::TransferDst, "DepthTex"
    });
    IX_TEST_CHECK(texUploadable.IsValid());
    IX_TEST_CHECK(texNoTransfer.IsValid());
    IX_TEST_CHECK(texDepth.IsValid());

    const usize expectedGpuBytes = (8ULL * 4ULL * 4ULL) * 3ULL;
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == expectedGpuBytes);

    const std::array<u8, 8U * 4U * 4U> pixels{};
    IX_TEST_CHECK(device.UploadTextureData(texUploadable, pixels.data(), pixels.size(), 8, 4, RhiFormat::RGBA8_SRGB));
    // Must NOT add sizeBytes again to allocatedGpuBytes
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == expectedGpuBytes);

    // Reject invalid UploadTextureData calls
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, nullptr, pixels.size(), 8, 4, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), 0, 8, 4, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), pixels.size() - 4, 8, 4, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), pixels.size(), 4, 4, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), pixels.size(), 8, 8, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), pixels.size(), 8, 4, RhiFormat::RGBA8_UNORM));
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), pixels.size(), 8, 4, RhiFormat::Unknown));
    IX_TEST_CHECK(!device.UploadTextureData(texNoTransfer, pixels.data(), pixels.size(), 8, 4, RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(!device.UploadTextureData(texDepth, pixels.data(), pixels.size(), 8, 4, RhiFormat::D32_FLOAT));

    device.DestroyTexture(texUploadable);
    // Stale handle rejected
    IX_TEST_CHECK(!device.UploadTextureData(texUploadable, pixels.data(), pixels.size(), 8, 4, RhiFormat::RGBA8_SRGB));

    device.DestroyTexture(texNoTransfer);
    device.DestroyTexture(texDepth);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
}

void TestDescriptorsAndUpdates(IRhiDevice& device) {
    // Reject invalid descriptor set layouts
    RhiDescriptorSetLayoutDesc emptyLayout{};
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(emptyLayout).IsValid());

    RhiDescriptorSetLayoutDesc overflowLayout{};
    overflowLayout.bindingCount = kMaxDescriptorBindingsPerSet + 1U;
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(overflowLayout).IsValid());

    RhiDescriptorSetLayoutDesc zeroCountLayout{};
    zeroCountLayout.bindingCount = 1;
    zeroCountLayout.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 0, RhiShaderStageFlags::Vertex};
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(zeroCountLayout).IsValid());

    RhiDescriptorSetLayoutDesc emptyStagesLayout{};
    emptyStagesLayout.bindingCount = 1;
    emptyStagesLayout.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::None};
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(emptyStagesLayout).IsValid());

    RhiDescriptorSetLayoutDesc duplicateBindingLayout{};
    duplicateBindingLayout.bindingCount = 2;
    duplicateBindingLayout.bindings[0]  = RhiDescriptorBinding{1, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex};
    duplicateBindingLayout.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Fragment};
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(duplicateBindingLayout).IsValid());

    // Valid descriptor set layout
    RhiDescriptorSetLayoutDesc layoutDesc{};
    layoutDesc.bindingCount = 3;
    layoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment};
    layoutDesc.bindings[1]  = RhiDescriptorBinding{1, RhiDescriptorType::CombinedImageSampler, 2, RhiShaderStageFlags::Fragment};
    layoutDesc.bindings[2]  = RhiDescriptorBinding{2, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    layoutDesc.debugName    = "MainSetLayout";

    const RhiDescriptorSetLayoutHandle staleLayout = device.CreateDescriptorSetLayout(layoutDesc);
    IX_TEST_CHECK(staleLayout.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorLayouts == 1);
    IX_TEST_CHECK(device.GetResourceStats().HasLeaks());
    device.DestroyDescriptorSetLayout(staleLayout);
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorLayouts == 0);

    // Stale layout rejected for CreateDescriptorSet
    IX_TEST_CHECK(!device.CreateDescriptorSet(staleLayout).IsValid());

    const RhiDescriptorSetLayoutHandle layout = device.CreateDescriptorSetLayout(layoutDesc);
    IX_TEST_CHECK(layout.IsValid());
    IX_TEST_CHECK(layout.index == staleLayout.index && layout.generation != staleLayout.generation);
    device.DestroyDescriptorSetLayout(staleLayout); // Stale destroy must be no-op
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorLayouts == 1);

    // Descriptor set lifecycle & stale protection
    const RhiDescriptorSetHandle staleSet = device.CreateDescriptorSet(layout);
    IX_TEST_CHECK(staleSet.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorSets == 1);
    device.DestroyDescriptorSet(staleSet);
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorSets == 0);

    const RhiDescriptorSetHandle set = device.CreateDescriptorSet(layout);
    IX_TEST_CHECK(set.IsValid());
    IX_TEST_CHECK(set.index == staleSet.index && set.generation != staleSet.generation);
    device.DestroyDescriptorSet(staleSet); // Stale destroy must not destroy live set
    IX_TEST_CHECK(device.GetResourceStats().liveDescriptorSets == 1);

    // Backing resources for UpdateDescriptorSet
    const RhiBufferHandle  ubo        = device.CreateBuffer(RhiBufferDesc{128, RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "UBO"});
    const RhiBufferHandle  ssbo       = device.CreateBuffer(RhiBufferDesc{256, RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "SSBO"});
    const RhiBufferHandle  vb         = device.CreateBuffer(RhiBufferDesc{64, RhiBufferUsage::Vertex, RhiMemoryUsage::GpuOnly, "VB"});
    const RhiTextureHandle sampledTex = device.CreateTexture(RhiTextureDesc{4, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled, "Sampled"});
    const RhiTextureHandle colorTex   = device.CreateTexture(RhiTextureDesc{4, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::ColorAttachment, "ColorOnly"});
    const RhiSamplerHandle sampler    = device.CreateSampler(RhiSamplerDesc{});

    const RhiBufferHandle  staleBuf     = device.CreateBuffer(RhiBufferDesc{64, RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "StaleBuf"});
    const RhiTextureHandle staleTex     = device.CreateTexture(RhiTextureDesc{4, 4, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled, "StaleTex"});
    const RhiSamplerHandle staleSampler = device.CreateSampler(RhiSamplerDesc{});
    device.DestroyBuffer(staleBuf);
    device.DestroyTexture(staleTex);
    device.DestroySampler(staleSampler);

    // Valid updates
    RhiDescriptorWrite writeUbo{};
    writeUbo.set          = set;
    writeUbo.binding      = 0;
    writeUbo.arrayElement = 0;
    writeUbo.type         = RhiDescriptorType::UniformBuffer;
    writeUbo.buffer       = ubo;
    writeUbo.bufferOffset = 0;
    writeUbo.bufferRange  = 128;
    IX_TEST_CHECK(device.UpdateDescriptorSet(writeUbo));

    // bufferRange == 0 means remaining buffer from bufferOffset
    writeUbo.bufferOffset = 64;
    writeUbo.bufferRange  = 0;
    IX_TEST_CHECK(device.UpdateDescriptorSet(writeUbo));

    RhiDescriptorWrite writeImg{};
    writeImg.set          = set;
    writeImg.binding      = 1;
    writeImg.arrayElement = 0;
    writeImg.type         = RhiDescriptorType::CombinedImageSampler;
    writeImg.texture      = sampledTex;
    writeImg.sampler      = sampler;
    IX_TEST_CHECK(device.UpdateDescriptorSet(writeImg));
    writeImg.arrayElement = 1;
    IX_TEST_CHECK(device.UpdateDescriptorSet(writeImg));

    RhiDescriptorWrite writeSsbo{};
    writeSsbo.set          = set;
    writeSsbo.binding      = 2;
    writeSsbo.arrayElement = 0;
    writeSsbo.type         = RhiDescriptorType::StorageBuffer;
    writeSsbo.buffer       = ssbo;
    writeSsbo.bufferOffset = 0;
    writeSsbo.bufferRange  = 256;
    IX_TEST_CHECK(device.UpdateDescriptorSet(writeSsbo));

    // Rejections on UpdateDescriptorSet
    RhiDescriptorWrite badWrite = writeUbo;
    badWrite.set = staleSet; // Stale set
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeUbo;
    badWrite.binding = 99; // Non-existent binding
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeUbo;
    badWrite.arrayElement = 1; // Out-of-range arrayElement (count == 1)
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeImg;
    badWrite.arrayElement = 2; // Out-of-range arrayElement (count == 2)
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    // Incompatible descriptor types
    badWrite = writeImg;
    badWrite.binding = 0; // Binding 0 expects UniformBuffer
    badWrite.arrayElement = 0;
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeUbo;
    badWrite.binding = 1; // Binding 1 expects CombinedImageSampler
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeSsbo;
    badWrite.binding = 0; // Binding 0 expects UniformBuffer, not StorageBuffer
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    // Wrong buffer usage / bounds / stale buffer
    badWrite = writeUbo;
    badWrite.buffer = vb; // Vertex buffer cannot bind as UniformBuffer
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeSsbo;
    badWrite.buffer = ubo; // Uniform buffer cannot bind as StorageBuffer
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeUbo;
    badWrite.bufferOffset = 128; // Offset at end (0 bytes remaining)
    badWrite.bufferRange  = 0;
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeUbo;
    badWrite.bufferOffset = 64;
    badWrite.bufferRange  = 65; // Exceeds 128 bytes
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeUbo;
    badWrite.buffer = staleBuf;
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    // Wrong texture usage / stale texture / stale sampler
    badWrite = writeImg;
    badWrite.arrayElement = 0;
    badWrite.texture      = colorTex; // Missing Sampled flag
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeImg;
    badWrite.arrayElement = 0;
    badWrite.texture      = staleTex;
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    badWrite = writeImg;
    badWrite.arrayElement = 0;
    badWrite.sampler      = staleSampler;
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badWrite));

    // Clean up all resources and verify zero leaks
    device.DestroySampler(sampler);
    device.DestroyTexture(colorTex);
    device.DestroyTexture(sampledTex);
    device.DestroyBuffer(vb);
    device.DestroyBuffer(ssbo);
    device.DestroyBuffer(ubo);
    device.DestroyDescriptorSet(set);
    device.DestroyDescriptorSetLayout(layout);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(stats.liveSamplers == 0);
    IX_TEST_CHECK(stats.liveDescriptorLayouts == 0);
    IX_TEST_CHECK(stats.liveDescriptorSets == 0);
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0);
    IX_TEST_CHECK(!stats.HasLeaks());
}

void TestPipelineDescriptorsPushConstantsAndCommands(IRhiDevice& device) {
    const std::array<u32, 4> fakeValidSpirv{kSpirvMagicNumber, 0x00010300U, 0U, 0U};
    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, fakeValidSpirv, "main", "VS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fakeValidSpirv, "main", "FS"});

    RhiDescriptorSetLayoutDesc layoutDescA{};
    layoutDescA.bindingCount = 1;
    layoutDescA.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex};
    const RhiDescriptorSetLayoutHandle layoutA = device.CreateDescriptorSetLayout(layoutDescA);

    RhiDescriptorSetLayoutDesc layoutDescB{};
    layoutDescB.bindingCount = 1;
    layoutDescB.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::CombinedImageSampler, 1, RhiShaderStageFlags::Fragment};
    const RhiDescriptorSetLayoutHandle layoutB = device.CreateDescriptorSetLayout(layoutDescB);

    const RhiDescriptorSetLayoutHandle staleLayout = device.CreateDescriptorSetLayout(layoutDescA);
    device.DestroyDescriptorSetLayout(staleLayout);

    const RhiDescriptorSetHandle setA     = device.CreateDescriptorSet(layoutA);
    const RhiDescriptorSetHandle setB     = device.CreateDescriptorSet(layoutB);
    const RhiDescriptorSetHandle staleSet = device.CreateDescriptorSet(layoutA);
    device.DestroyDescriptorSet(staleSet);

    RhiGraphicsPipelineDesc basePipe{};
    basePipe.vertexShader   = vs;
    basePipe.fragmentShader = fs;
    basePipe.colorFormat    = RhiFormat::BGRA8_SRGB;

    // Reject stale layout & too many layouts
    {
        const std::array<RhiDescriptorSetLayoutHandle, 1> badLayouts{staleLayout};
        RhiGraphicsPipelineDesc p = basePipe;
        p.descriptorSetLayouts    = badLayouts;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(p).IsValid());
    }
    {
        const std::array<RhiDescriptorSetLayoutHandle, kMaxDescriptorSetsPerPipeline + 1U> tooManyLayouts{
            layoutA, layoutA, layoutA, layoutA, layoutA
        };
        RhiGraphicsPipelineDesc p = basePipe;
        p.descriptorSetLayouts    = tooManyLayouts;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(p).IsValid());
    }

    // Reject invalid push constant ranges in pipeline creation
    const std::array<RhiPushConstantRange, 7> badRanges{{
        {RhiShaderStageFlags::None, 0, 16},
        {RhiShaderStageFlags::Vertex, 0, 0},
        {RhiShaderStageFlags::Vertex, 2, 16},
        {RhiShaderStageFlags::Vertex, 0, 14},
        {RhiShaderStageFlags::Vertex, 0, kMaxPushConstantSizeBytes + 4U},
        {RhiShaderStageFlags::Vertex, 124, 8},
        {RhiShaderStageFlags::Vertex, 0xFFFFFFFCU, 8}
    }};
    for (const auto& badRange : badRanges) {
        const std::array<RhiPushConstantRange, 1> single{badRange};
        RhiGraphicsPipelineDesc p = basePipe;
        p.pushConstantRanges      = single;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(p).IsValid());
    }
    {
        const std::array<RhiPushConstantRange, kMaxPushConstantRangesPerPipeline + 1U> tooManyRanges{{
            {RhiShaderStageFlags::Vertex, 0, 16},
            {RhiShaderStageFlags::Vertex, 16, 16},
            {RhiShaderStageFlags::Vertex, 32, 16},
            {RhiShaderStageFlags::Vertex, 48, 16},
            {RhiShaderStageFlags::Vertex, 64, 16}
        }};
        RhiGraphicsPipelineDesc p = basePipe;
        p.pushConstantRanges      = tooManyRanges;
        IX_TEST_CHECK(!device.CreateGraphicsPipeline(p).IsValid());
    }

    // Valid pipelines
    const std::array<RhiDescriptorSetLayoutHandle, 1> validLayouts{layoutA};
    const std::array<RhiPushConstantRange, 1> validPushRanges{{
        {RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment, 16, 64} // Covers [16, 80)
    }};

    RhiGraphicsPipelineDesc validPipeDesc = basePipe;
    validPipeDesc.descriptorSetLayouts    = validLayouts;
    validPipeDesc.pushConstantRanges      = validPushRanges;
    const RhiPipelineHandle pipe = device.CreateGraphicsPipeline(validPipeDesc);
    IX_TEST_CHECK(pipe.IsValid());

    const RhiPipelineHandle pipeNoPush = device.CreateGraphicsPipeline(basePipe);
    IX_TEST_CHECK(pipeNoPush.IsValid());

    const RhiPipelineHandle stalePipe = device.CreateGraphicsPipeline(validPipeDesc);
    IX_TEST_CHECK(stalePipe.IsValid());
    device.DestroyPipeline(stalePipe);

    // Command list recording checks for BindDescriptorSet & PushConstants
    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle.backend = WsiBackend::Headless;
    scDesc.width                = 640;
    scDesc.height               = 480;
    scDesc.enableDepth          = true;
    auto swapchain = device.CreateSwapchain(scDesc);
    IX_TEST_CHECK(swapchain != nullptr);
    IX_TEST_CHECK(swapchain->HasDepthBuffer());
    IX_TEST_CHECK(swapchain->GetDepthFormat() == RhiFormat::D32_FLOAT);

    u32 imageIndex = 0;
    IX_TEST_CHECK(swapchain->AcquireNextImage(imageIndex) == RhiResult::Success);

    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    RhiRenderPassBeginDesc rp{};
    rp.swapchain           = swapchain.get();
    rp.swapchainImageIndex = imageIndex;
    rp.depth.enableDepth   = true;
    cmd->BeginRenderPass(rp);
    cmd->BindPipeline(pipe);

    // BindDescriptorSet valid & invalid cases
    IX_TEST_CHECK(cmd->BindDescriptorSet(0, pipe, setA));
    IX_TEST_CHECK(!cmd->BindDescriptorSet(1, pipe, setA));       // Out of range setIndex
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, pipe, setB));       // Layout mismatch
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, stalePipe, setA));  // Stale pipeline
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, pipe, staleSet));   // Stale descriptor set
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, pipeNoPush, setA)); // Pipeline has 0 layouts

    // PushConstants valid cases (full range + sub-ranges with matching stage bits)
    const std::array<u32, 33> pcData{}; // 132 bytes
    const RhiShaderStageFlags vfStages = RhiShaderStageFlags::Vertex | RhiShaderStageFlags::Fragment;
    IX_TEST_CHECK(cmd->PushConstants(pipe, vfStages, 16, 64, pcData.data()));
    IX_TEST_CHECK(cmd->PushConstants(pipe, vfStages, 16, 32, pcData.data()));
    IX_TEST_CHECK(cmd->PushConstants(pipe, vfStages, 48, 32, pcData.data()));

    // PushConstants invalid cases
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::Vertex, 16, 32, pcData.data()));                 // Missing Fragment bit (VUID-01796)
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 16, 32, nullptr));                                          // Null data
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::None, 16, 32, pcData.data()));                   // Empty stages
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 16, 0, pcData.data()));                                     // Zero size
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 0, 132, pcData.data()));                                    // > 128 bytes
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 124, 8, pcData.data()));                                    // offset + size > 128
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 18, 16, pcData.data()));                                    // Unaligned offset
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 16, 18, pcData.data()));                                    // Unaligned size
    IX_TEST_CHECK(!cmd->PushConstants(stalePipe, vfStages, 16, 32, pcData.data()));                               // Stale pipeline
    IX_TEST_CHECK(!cmd->PushConstants(pipeNoPush, RhiShaderStageFlags::Vertex, 0, 16, pcData.data()));            // Pipeline has no ranges
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::Compute, 16, 32, pcData.data()));                // Stage mismatch
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages | RhiShaderStageFlags::Compute, 16, 32, pcData.data()));     // Extra undeclared stage bit
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 12, 16, pcData.data()));                                    // Starts before range [16, 80)
    IX_TEST_CHECK(!cmd->PushConstants(pipe, vfStages, 64, 20, pcData.data()));                                    // Extends past range [16, 80)

    cmd->Draw(3, 1, 0, 0);
    cmd->EndRenderPass();
    IX_TEST_CHECK(cmd->End());

    // Commands rejected when not recording
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, pipe, setA));
    IX_TEST_CHECK(!cmd->PushConstants(pipe, RhiShaderStageFlags::Vertex, 16, 32, pcData.data()));

    IX_TEST_CHECK(device.SubmitCommandList(cmd, swapchain.get(), imageIndex));
    IX_TEST_CHECK(swapchain->Present(imageIndex) == RhiResult::Success);

    // Clean up & verify zero leaks
    device.WaitIdle();
    device.DestroyPipeline(pipeNoPush);
    device.DestroyPipeline(pipe);
    device.DestroyDescriptorSet(setB);
    device.DestroyDescriptorSet(setA);
    device.DestroyDescriptorSetLayout(layoutB);
    device.DestroyDescriptorSetLayout(layoutA);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);
}

void TestSwapchainDepthAndRenderPassGuard(IRhiDevice& device) {
    // 1. Default swapchain (enableDepth == false)
    RhiSwapchainDesc noDepthDesc{};
    noDepthDesc.windowHandle.backend = WsiBackend::Headless;
    noDepthDesc.width                = 320;
    noDepthDesc.height               = 240;
    IX_TEST_CHECK(!noDepthDesc.enableDepth);
    IX_TEST_CHECK(noDepthDesc.preferredDepthFormat == RhiFormat::D32_FLOAT);

    auto noDepthSc = device.CreateSwapchain(noDepthDesc);
    IX_TEST_CHECK(noDepthSc != nullptr);
    IX_TEST_CHECK(!noDepthSc->HasDepthBuffer());
    IX_TEST_CHECK(noDepthSc->GetDepthFormat() == RhiFormat::Unknown);

    // BeginRenderPass with depth.enableDepth == true on a swapchain without depth must NOT open the pass
    u32 imageIndex = 0;
    IX_TEST_CHECK(noDepthSc->AcquireNextImage(imageIndex) == RhiResult::Success);
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    RhiRenderPassBeginDesc invalidDepthRp{};
    invalidDepthRp.swapchain           = noDepthSc.get();
    invalidDepthRp.swapchainImageIndex = imageIndex;
    invalidDepthRp.depth.enableDepth   = true;
    cmd->BeginRenderPass(invalidDepthRp);
    // End() succeeds directly only if BeginRenderPass rejected opening the render pass
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, noDepthSc.get(), imageIndex));
    IX_TEST_CHECK(noDepthSc->Present(imageIndex) == RhiResult::Success);

    // 2. Depth-enabled swapchain with D24_UNORM_S8_UINT
    RhiSwapchainDesc depth24Desc = noDepthDesc;
    depth24Desc.enableDepth          = true;
    depth24Desc.preferredDepthFormat = RhiFormat::D24_UNORM_S8_UINT;
    auto depth24Sc = device.CreateSwapchain(depth24Desc);
    IX_TEST_CHECK(depth24Sc != nullptr);
    IX_TEST_CHECK(depth24Sc->HasDepthBuffer());
    IX_TEST_CHECK(depth24Sc->GetDepthFormat() == RhiFormat::D24_UNORM_S8_UINT);

    // 3. Depth-enabled swapchain with non-depth preferred format falls back to D32_FLOAT
    RhiSwapchainDesc fallbackDesc = noDepthDesc;
    fallbackDesc.enableDepth          = true;
    fallbackDesc.preferredDepthFormat = RhiFormat::RGBA8_SRGB;
    auto fallbackSc = device.CreateSwapchain(fallbackDesc);
    IX_TEST_CHECK(fallbackSc != nullptr);
    IX_TEST_CHECK(fallbackSc->HasDepthBuffer());
    IX_TEST_CHECK(fallbackSc->GetDepthFormat() == RhiFormat::D32_FLOAT);

    // 4. Frames-in-flight contract on NullRhiSwapchain (0 -> 1 -> 0)
    IX_TEST_CHECK(fallbackSc->GetMaxFramesInFlight() == 2);
    IX_TEST_CHECK(fallbackSc->GetCurrentFrameIndex() == 0);

    u32 imgIdx = 0;
    IX_TEST_CHECK(fallbackSc->AcquireNextImage(imgIdx) == RhiResult::Success);
    IX_TEST_CHECK(fallbackSc->Present(imgIdx) == RhiResult::Success);
    IX_TEST_CHECK(fallbackSc->GetCurrentFrameIndex() == 1);

    IX_TEST_CHECK(fallbackSc->AcquireNextImage(imgIdx) == RhiResult::Success);
    IX_TEST_CHECK(fallbackSc->Present(imgIdx) == RhiResult::Success);
    IX_TEST_CHECK(fallbackSc->GetCurrentFrameIndex() == 0);
}

void TestM5AbiFormatsAndTextures(IRhiDevice& device) {
    // 1. ABI layout, new GpuCapabilities defaults & ToString for HDR/LUT formats
    static_assert(sizeof(RhiQueryPoolHandle) == 8 && alignof(RhiQueryPoolHandle) == 4);

    const GpuCapabilities caps = device.GetGpuCapabilities();
    IX_TEST_CHECK(!caps.supportsBindless);
    IX_TEST_CHECK(caps.maxBindlessTextures == 0U);
    IX_TEST_CHECK(!caps.supportsTimestampQueries);
    IX_TEST_CHECK(caps.timestampPeriodNs == 0.0f);

    IX_TEST_CHECK(std::strcmp(ToString(RhiFormat::RGBA16_FLOAT), "RGBA16_FLOAT") == 0);
    IX_TEST_CHECK(std::strcmp(ToString(RhiFormat::R16G16_FLOAT), "R16G16_FLOAT") == 0);
    IX_TEST_CHECK(std::strcmp(ToString(RhiFormat::RGBA32_FLOAT), "RGBA32_FLOAT") == 0);

    // 2. Texture2DArray and TextureCube creation & rejections
    RhiTextureDesc zeroLayers{};
    zeroLayers.width       = 64;
    zeroLayers.height      = 64;
    zeroLayers.mipLevels   = 1;
    zeroLayers.format      = RhiFormat::RGBA16_FLOAT;
    zeroLayers.usage       = RhiTextureUsage::Sampled;
    zeroLayers.type        = RhiTextureType::Texture2DArray;
    zeroLayers.arrayLayers = 0;
    IX_TEST_CHECK(!device.CreateTexture(zeroLayers).IsValid());

    RhiTextureDesc nonSquareCube{};
    nonSquareCube.width       = 64;
    nonSquareCube.height      = 32;
    nonSquareCube.mipLevels   = 1;
    nonSquareCube.format      = RhiFormat::RGBA16_FLOAT;
    nonSquareCube.usage       = RhiTextureUsage::Sampled;
    nonSquareCube.type        = RhiTextureType::TextureCube;
    nonSquareCube.arrayLayers = 6;
    IX_TEST_CHECK(!device.CreateTexture(nonSquareCube).IsValid());

    RhiTextureDesc badLayersCube = nonSquareCube;
    badLayersCube.height         = 64;
    badLayersCube.arrayLayers    = 4; // Must be >= 6 and multiple of 6
    IX_TEST_CHECK(!device.CreateTexture(badLayersCube).IsValid());
    badLayersCube.arrayLayers    = 9;
    IX_TEST_CHECK(!device.CreateTexture(badLayersCube).IsValid());

    RhiTextureDesc tooManyMips{};
    tooManyMips.width       = 16;
    tooManyMips.height      = 8;
    tooManyMips.mipLevels   = 6; // maxPossibleMips(16, 8) == 5 (16,8,4,2,1)
    tooManyMips.format      = RhiFormat::RGBA16_FLOAT;
    tooManyMips.usage       = RhiTextureUsage::Sampled;
    IX_TEST_CHECK(!device.CreateTexture(tooManyMips).IsValid());

    // Valid Texture2DArray (CSM depth cascades: 4 layers)
    RhiTextureDesc csmDesc{};
    csmDesc.width       = 64;
    csmDesc.height      = 64;
    csmDesc.mipLevels   = 1;
    csmDesc.format      = RhiFormat::D32_FLOAT;
    csmDesc.usage       = RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled;
    csmDesc.debugName   = "CsmArray";
    csmDesc.type        = RhiTextureType::Texture2DArray;
    csmDesc.arrayLayers = 4;
    const RhiTextureHandle csmTex = device.CreateTexture(csmDesc);
    IX_TEST_CHECK(csmTex.IsValid());

    // Valid TextureCube with mip chain (IBL prefilter: 16x16, 5 mips, 6 faces)
    RhiTextureDesc cubeDesc{};
    cubeDesc.width       = 16;
    cubeDesc.height      = 16;
    cubeDesc.mipLevels   = 5;
    cubeDesc.format      = RhiFormat::RGBA16_FLOAT;
    cubeDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::Storage;
    cubeDesc.debugName   = "IblCube";
    cubeDesc.type        = RhiTextureType::TextureCube;
    cubeDesc.arrayLayers = 6;
    const RhiTextureHandle cubeTex = device.CreateTexture(cubeDesc);
    IX_TEST_CHECK(cubeTex.IsValid());

    // UploadTextureData with RGBA32_FLOAT (16 B/px) and RGBA16_FLOAT (8 B/px)
    const RhiTextureHandle hdr32Tex = device.CreateTexture(RhiTextureDesc{
        4, 4, 1, RhiFormat::RGBA32_FLOAT, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "Hdr32"
    });
    const RhiTextureHandle hdr16Tex = device.CreateTexture(RhiTextureDesc{
        4, 4, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst, "Hdr16"
    });
    const RhiTextureHandle lutTex = device.CreateTexture(RhiTextureDesc{
        4, 4, 1, RhiFormat::R16G16_FLOAT, RhiTextureUsage::Sampled | RhiTextureUsage::Storage, "BrdfLut"
    });
    IX_TEST_CHECK(hdr32Tex.IsValid() && hdr16Tex.IsValid() && lutTex.IsValid());

    const std::vector<u8> pixels32(4U * 4U * 16U, 0U);
    const std::vector<u8> pixels16(4U * 4U * 8U, 0U);
    IX_TEST_CHECK(device.UploadTextureData(hdr32Tex, pixels32.data(), pixels32.size(), 4, 4, RhiFormat::RGBA32_FLOAT));
    IX_TEST_CHECK(!device.UploadTextureData(hdr32Tex, pixels16.data(), pixels16.size(), 4, 4, RhiFormat::RGBA32_FLOAT));
    IX_TEST_CHECK(device.UploadTextureData(hdr16Tex, pixels16.data(), pixels16.size(), 4, 4, RhiFormat::RGBA16_FLOAT));

    // Shadow compare sampler
    RhiSamplerDesc shadowSamplerDesc{};
    shadowSamplerDesc.minFilter     = RhiFilterMode::Linear;
    shadowSamplerDesc.magFilter     = RhiFilterMode::Linear;
    shadowSamplerDesc.addressU      = RhiAddressMode::ClampToEdge;
    shadowSamplerDesc.addressV      = RhiAddressMode::ClampToEdge;
    shadowSamplerDesc.addressW      = RhiAddressMode::ClampToEdge;
    shadowSamplerDesc.compareEnable = true;
    shadowSamplerDesc.compareOp     = RhiCompareOp::LessOrEqual;
    const RhiSamplerHandle shadowSampler = device.CreateSampler(shadowSamplerDesc);
    IX_TEST_CHECK(shadowSampler.IsValid());

    device.DestroySampler(shadowSampler);
    device.DestroyTexture(lutTex);
    device.DestroyTexture(hdr16Tex);
    device.DestroyTexture(hdr32Tex);
    device.DestroyTexture(cubeTex);
    device.DestroyTexture(csmTex);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
}

void TestReadbackBindlessAndStorageImages(IRhiDevice& device) {
    // 1. ReadbackBufferData validation
    const RhiBufferHandle readbackBuf = device.CreateBuffer(RhiBufferDesc{
        128, RhiBufferUsage::TransferDst | RhiBufferUsage::Storage, RhiMemoryUsage::GpuToCpu, "ReadbackBuf"
    });
    const RhiBufferHandle gpuOnlyBuf = device.CreateBuffer(RhiBufferDesc{
        128, RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc, RhiMemoryUsage::GpuOnly, "GpuOnlyBuf"
    });
    const RhiBufferHandle cpuToGpuBuf = device.CreateBuffer(RhiBufferDesc{
        128, RhiBufferUsage::Uniform, RhiMemoryUsage::CpuToGpu, "CpuToGpuBuf"
    });
    IX_TEST_CHECK(readbackBuf.IsValid() && gpuOnlyBuf.IsValid() && cpuToGpuBuf.IsValid());

    std::array<u8, 64> readOut{};
    readOut.fill(0xAAU);
    IX_TEST_CHECK(device.ReadbackBufferData(readbackBuf, readOut.data(), readOut.size(), 0));
    IX_TEST_CHECK(readOut[0] == 0U && readOut[63] == 0U);
    IX_TEST_CHECK(device.ReadbackBufferData(readbackBuf, readOut.data(), readOut.size(), 64));

    // Rejections
    IX_TEST_CHECK(!device.ReadbackBufferData(readbackBuf, nullptr, readOut.size(), 0));
    IX_TEST_CHECK(!device.ReadbackBufferData(readbackBuf, readOut.data(), 0, 0));
    IX_TEST_CHECK(!device.ReadbackBufferData(readbackBuf, readOut.data(), readOut.size(), 65)); // Out of bounds
    IX_TEST_CHECK(!device.ReadbackBufferData(gpuOnlyBuf, readOut.data(), readOut.size(), 0));
    IX_TEST_CHECK(!device.ReadbackBufferData(cpuToGpuBuf, readOut.data(), readOut.size(), 0));

    device.DestroyBuffer(readbackBuf);
    IX_TEST_CHECK(!device.ReadbackBufferData(readbackBuf, readOut.data(), readOut.size(), 0)); // Stale handle

    // 2. Bindless layout (UpdateAfterBind + PartiallyBound) & StorageImage descriptors
    RhiDescriptorSetLayoutDesc badBindless{};
    badBindless.bindingCount        = 1;
    badBindless.updateAfterBindPool = false; // Missing pool flag
    badBindless.bindings[0]         = RhiDescriptorBinding{
        0, RhiDescriptorType::CombinedImageSampler, 64, RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::PartiallyBound | RhiDescriptorBindingFlags::UpdateAfterBind
    };
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(badBindless).IsValid());

    RhiDescriptorSetLayoutDesc overflowBindless = badBindless;
    overflowBindless.updateAfterBindPool        = true;
    overflowBindless.bindings[0].count          = kDefaultMaxBindlessTextures + 1U;
    IX_TEST_CHECK(!device.CreateDescriptorSetLayout(overflowBindless).IsValid());

    RhiDescriptorSetLayoutDesc bindlessDesc{};
    bindlessDesc.bindingCount        = 2;
    bindlessDesc.updateAfterBindPool = true;
    bindlessDesc.bindings[0]         = RhiDescriptorBinding{
        0, RhiDescriptorType::CombinedImageSampler, 64, RhiShaderStageFlags::Fragment,
        RhiDescriptorBindingFlags::PartiallyBound | RhiDescriptorBindingFlags::UpdateAfterBind
    };
    bindlessDesc.bindings[1]         = RhiDescriptorBinding{
        1, RhiDescriptorType::StorageImage, 1, RhiShaderStageFlags::Compute,
        RhiDescriptorBindingFlags::None
    };
    const RhiDescriptorSetLayoutHandle bindlessLayout = device.CreateDescriptorSetLayout(bindlessDesc);
    IX_TEST_CHECK(bindlessLayout.IsValid());

    const RhiDescriptorSetHandle bindlessSet = device.CreateDescriptorSet(bindlessLayout);
    IX_TEST_CHECK(bindlessSet.IsValid());

    RhiTextureDesc storageTexDesc{};
    storageTexDesc.width       = 32;
    storageTexDesc.height      = 32;
    storageTexDesc.mipLevels   = 4;
    storageTexDesc.format      = RhiFormat::RGBA16_FLOAT;
    storageTexDesc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::Storage;
    storageTexDesc.type        = RhiTextureType::Texture2DArray;
    storageTexDesc.arrayLayers = 6;
    const RhiTextureHandle storageTex = device.CreateTexture(storageTexDesc);

    const RhiTextureHandle nonStorageTex = device.CreateTexture(RhiTextureDesc{
        16, 16, 1, RhiFormat::RGBA8_SRGB, RhiTextureUsage::Sampled, "NoStorage"
    });
    const RhiTextureHandle depthStorageTex = device.CreateTexture(RhiTextureDesc{
        16, 16, 1, RhiFormat::D32_FLOAT, RhiTextureUsage::DepthStencil | RhiTextureUsage::Storage, "DepthStorage"
    });
    const RhiSamplerHandle sampler = device.CreateSampler(RhiSamplerDesc{});
    IX_TEST_CHECK(storageTex.IsValid() && nonStorageTex.IsValid() && depthStorageTex.IsValid() && sampler.IsValid());

    // Bindless texture array write with subresource validation
    RhiDescriptorWrite wBindless{};
    wBindless.set             = bindlessSet;
    wBindless.binding         = 0;
    wBindless.arrayElement    = 17;
    wBindless.type            = RhiDescriptorType::CombinedImageSampler;
    wBindless.texture         = storageTex;
    wBindless.sampler         = sampler;
    wBindless.mipLevel        = 2;
    wBindless.baseArrayLayer  = 2;
    wBindless.arrayLayerCount = 4;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wBindless));

    wBindless.arrayLayerCount = kAllSubresources; // Remaining layers
    IX_TEST_CHECK(device.UpdateDescriptorSet(wBindless));

    // Reject out-of-range mipLevel / arrayLayer on CombinedImageSampler
    wBindless.mipLevel = 4;
    IX_TEST_CHECK(!device.UpdateDescriptorSet(wBindless));
    wBindless.mipLevel        = 0;
    wBindless.baseArrayLayer  = 4;
    wBindless.arrayLayerCount = 3; // 4 + 3 > 6
    IX_TEST_CHECK(!device.UpdateDescriptorSet(wBindless));

    // StorageImage valid writes & rejections
    RhiDescriptorWrite wStorage{};
    wStorage.set             = bindlessSet;
    wStorage.binding         = 1;
    wStorage.arrayElement    = 0;
    wStorage.type            = RhiDescriptorType::StorageImage;
    wStorage.texture         = storageTex;
    wStorage.mipLevel        = 3;
    wStorage.baseArrayLayer  = 0;
    wStorage.arrayLayerCount = 6;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wStorage));

    RhiDescriptorWrite badStorage = wStorage;
    badStorage.texture = nonStorageTex; // Missing Storage flag
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badStorage));

    badStorage = wStorage;
    badStorage.texture = depthStorageTex; // Depth texture rejected for StorageImage
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badStorage));

    badStorage = wStorage;
    badStorage.mipLevel = 4; // Out of range
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badStorage));

    badStorage = wStorage;
    badStorage.baseArrayLayer  = 5;
    badStorage.arrayLayerCount = 2; // Exceeds 6 layers
    IX_TEST_CHECK(!device.UpdateDescriptorSet(badStorage));

    device.DestroySampler(sampler);
    device.DestroyTexture(depthStorageTex);
    device.DestroyTexture(nonStorageTex);
    device.DestroyTexture(storageTex);
    device.DestroyDescriptorSet(bindlessSet);
    device.DestroyDescriptorSetLayout(bindlessLayout);
    device.DestroyBuffer(cpuToGpuBuf);
    device.DestroyBuffer(gpuOnlyBuf);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
}

void TestDepthOnlyAndComputePipelines(IRhiDevice& device) {
    const std::array<u32, 4> fakeSpirv{kSpirvMagicNumber, 0x00010600U, 0U, 0U};
    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, fakeSpirv, "main", "VS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fakeSpirv, "main", "FS"});
    const RhiShaderHandle cs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Compute, fakeSpirv, "main", "CS"});
    IX_TEST_CHECK(vs.IsValid() && fs.IsValid() && cs.IsValid());

    // 1. Graphics pipeline depth-only mode vs rejections
    RhiGraphicsPipelineDesc noFormats{};
    noFormats.vertexShader   = vs;
    noFormats.fragmentShader = fs;
    noFormats.colorFormat    = RhiFormat::Unknown;
    noFormats.depthFormat    = RhiFormat::Unknown;
    IX_TEST_CHECK(!device.CreateGraphicsPipeline(noFormats).IsValid());

    RhiGraphicsPipelineDesc colorNoFs{};
    colorNoFs.vertexShader = vs;
    colorNoFs.colorFormat  = RhiFormat::RGBA16_FLOAT;
    IX_TEST_CHECK(!device.CreateGraphicsPipeline(colorNoFs).IsValid());

    RhiGraphicsPipelineDesc depthOnlyDesc{};
    depthOnlyDesc.vertexShader     = vs;
    depthOnlyDesc.colorFormat      = RhiFormat::Unknown;
    depthOnlyDesc.depthFormat      = RhiFormat::D32_FLOAT;
    depthOnlyDesc.depthTestEnable  = true;
    depthOnlyDesc.depthWriteEnable = true;
    depthOnlyDesc.depthCompareOp   = RhiCompareOp::LessOrEqual;
    depthOnlyDesc.depthBiasEnable  = true;
    const RhiPipelineHandle depthOnlyPipe = device.CreateGraphicsPipeline(depthOnlyDesc);
    IX_TEST_CHECK(depthOnlyPipe.IsValid());

    // Depth-only with fragment shader (alpha-mask shadow pass) also valid
    depthOnlyDesc.fragmentShader = fs;
    const RhiPipelineHandle depthAlphaPipe = device.CreateGraphicsPipeline(depthOnlyDesc);
    IX_TEST_CHECK(depthAlphaPipe.IsValid());

    // 2. Compute pipeline creation & rejections
    RhiDescriptorSetLayoutDesc compLayoutDesc{};
    compLayoutDesc.bindingCount = 1;
    compLayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::StorageBuffer, 1, RhiShaderStageFlags::Compute};
    const RhiDescriptorSetLayoutHandle compLayout = device.CreateDescriptorSetLayout(compLayoutDesc);
    const RhiDescriptorSetHandle       compSet    = device.CreateDescriptorSet(compLayout);

    RhiDescriptorSetLayoutDesc gfxLayoutDesc{};
    gfxLayoutDesc.bindingCount = 1;
    gfxLayoutDesc.bindings[0]  = RhiDescriptorBinding{0, RhiDescriptorType::UniformBuffer, 1, RhiShaderStageFlags::Vertex};
    const RhiDescriptorSetLayoutHandle gfxLayout = device.CreateDescriptorSetLayout(gfxLayoutDesc);
    const RhiDescriptorSetHandle       gfxSet    = device.CreateDescriptorSet(gfxLayout);

    RhiComputePipelineDesc badComp{};
    badComp.computeShader = vs; // Wrong stage
    IX_TEST_CHECK(!device.CreateComputePipeline(badComp).IsValid());

    const std::array<RhiDescriptorSetLayoutHandle, 1> compLayouts{compLayout};
    const std::array<RhiPushConstantRange, 1>         compPushRanges{{
        {RhiShaderStageFlags::Compute, 0, 32}
    }};
    RhiComputePipelineDesc compDesc{};
    compDesc.computeShader        = cs;
    compDesc.descriptorSetLayouts = compLayouts;
    compDesc.pushConstantRanges   = compPushRanges;
    compDesc.debugName            = "ClusterCullCS";
    const RhiPipelineHandle compPipe = device.CreateComputePipeline(compDesc);
    IX_TEST_CHECK(compPipe.IsValid());

    const std::array<RhiDescriptorSetLayoutHandle, 1> gfxLayouts{gfxLayout};
    RhiGraphicsPipelineDesc gfxDesc{};
    gfxDesc.vertexShader         = vs;
    gfxDesc.fragmentShader       = fs;
    gfxDesc.colorFormat          = RhiFormat::RGBA16_FLOAT;
    gfxDesc.descriptorSetLayouts = gfxLayouts;
    const RhiPipelineHandle gfxPipe = device.CreateGraphicsPipeline(gfxDesc);
    IX_TEST_CHECK(gfxPipe.IsValid());

    // 3. CommandList: Compute bind, Dispatch, PushConstants & Graphics<->Compute separation
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    // Dispatch without bound compute pipeline rejected
    IX_TEST_CHECK(!cmd->Dispatch(1, 1, 1));

    // Graphics<->Compute cross-bind rejections
    IX_TEST_CHECK(!cmd->BindComputePipeline(gfxPipe));
    IX_TEST_CHECK(!cmd->BindComputeDescriptorSet(0, gfxPipe, gfxSet));
    IX_TEST_CHECK(!cmd->BindDescriptorSet(0, compPipe, compSet));

    // Valid Compute bind, descriptor, push constants & dispatch
    const std::array<u32, 8> pcData{};
    IX_TEST_CHECK(cmd->BindComputePipeline(compPipe));
    IX_TEST_CHECK(cmd->BindComputeDescriptorSet(0, compPipe, compSet));
    IX_TEST_CHECK(cmd->PushConstants(compPipe, RhiShaderStageFlags::Compute, 0, 32, pcData.data()));
    IX_TEST_CHECK(!cmd->PushConstants(compPipe, RhiShaderStageFlags::Vertex, 0, 16, pcData.data()));
    IX_TEST_CHECK(cmd->Dispatch(16, 9, 24));
    IX_TEST_CHECK(!cmd->Dispatch(0, 1, 1));
    IX_TEST_CHECK(!cmd->Dispatch(1, 0, 1));
    IX_TEST_CHECK(!cmd->Dispatch(1, 1, 0));

    // Dispatch inside a RenderPass must be rejected
    const RhiTextureHandle offscreenColor = device.CreateTexture(RhiTextureDesc{
        64, 64, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled, "OffColor"
    });
    RhiRenderPassBeginDesc rp{};
    rp.colorAttachmentCount        = 1;
    rp.colorAttachments[0].texture = offscreenColor;
    rp.renderWidth                 = 64;
    rp.renderHeight                = 64;
    cmd->BeginRenderPass(rp);
    IX_TEST_CHECK(!cmd->Dispatch(1, 1, 1));
    cmd->EndRenderPass();

    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd));

    device.DestroyTexture(offscreenColor);
    device.DestroyPipeline(gfxPipe);
    device.DestroyPipeline(compPipe);
    device.DestroyPipeline(depthAlphaPipe);
    device.DestroyPipeline(depthOnlyPipe);
    device.DestroyDescriptorSet(gfxSet);
    device.DestroyDescriptorSetLayout(gfxLayout);
    device.DestroyDescriptorSet(compSet);
    device.DestroyDescriptorSetLayout(compLayout);
    device.DestroyShader(cs);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
}

void TestOffscreenPassesBarriersTransfersAndTimestamps(IRhiDevice& device) {
    // 1. Setup textures, buffers & swapchain
    RhiTextureDesc hdrDesc{};
    hdrDesc.width     = 128;
    hdrDesc.height    = 64;
    hdrDesc.mipLevels = 4; // 128x64 -> 64x32 -> 32x16 -> 16x8
    hdrDesc.format    = RhiFormat::RGBA16_FLOAT;
    hdrDesc.usage     = RhiTextureUsage::ColorAttachment | RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc;
    const RhiTextureHandle hdrColor = device.CreateTexture(hdrDesc);

    RhiTextureDesc csmDesc{};
    csmDesc.width       = 128;
    csmDesc.height      = 64;
    csmDesc.mipLevels   = 1;
    csmDesc.format      = RhiFormat::D32_FLOAT;
    csmDesc.usage       = RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled;
    csmDesc.type        = RhiTextureType::Texture2DArray;
    csmDesc.arrayLayers = 4;
    const RhiTextureHandle csmDepth = device.CreateTexture(csmDesc);

    const RhiTextureHandle sampledOnly = device.CreateTexture(RhiTextureDesc{
        128, 64, 1, RhiFormat::RGBA16_FLOAT, RhiTextureUsage::Sampled, "SampledOnly"
    });

    const RhiBufferHandle srcBuf = device.CreateBuffer(RhiBufferDesc{
        256, RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst | RhiBufferUsage::Indirect,
        RhiMemoryUsage::GpuOnly, "SrcBuf"
    });
    const RhiBufferHandle dstBuf = device.CreateBuffer(RhiBufferDesc{
        256, RhiBufferUsage::Storage | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuToCpu, "DstBuf"
    });
    const RhiBufferHandle noTransferBuf = device.CreateBuffer(RhiBufferDesc{
        256, RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "NoTransferBuf"
    });
    const RhiBufferHandle staleBuf = device.CreateBuffer(RhiBufferDesc{
        64, RhiBufferUsage::TransferSrc | RhiBufferUsage::TransferDst, RhiMemoryUsage::GpuOnly, "StaleBuf"
    });
    device.DestroyBuffer(staleBuf);

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle.backend = WsiBackend::Headless;
    scDesc.width                = 128;
    scDesc.height               = 64;
    auto swapchain = device.CreateSwapchain(scDesc);
    IX_TEST_CHECK(swapchain != nullptr);

    // 2. Timestamp QueryPool lifecycle, leak detection & stale protection
    IX_TEST_CHECK(!device.CreateTimestampQueryPool(RhiQueryPoolDesc{0, "EmptyPool"}).IsValid());

    const RhiQueryPoolHandle stalePool = device.CreateTimestampQueryPool(RhiQueryPoolDesc{4, "StalePool"});
    IX_TEST_CHECK(stalePool.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().liveQueryPools == 1U);
    IX_TEST_CHECK(device.GetResourceStats().HasLeaks());
    device.DestroyQueryPool(stalePool);
    IX_TEST_CHECK(device.GetResourceStats().liveQueryPools == 0U);

    const RhiQueryPoolHandle queryPool = device.CreateTimestampQueryPool(RhiQueryPoolDesc{4, "FrameTimestamps"});
    IX_TEST_CHECK(queryPool.IsValid());
    IX_TEST_CHECK(queryPool.index == stalePool.index && queryPool.generation != stalePool.generation);
    device.DestroyQueryPool(stalePool); // Stale destroy must NOT destroy live pool
    IX_TEST_CHECK(device.GetResourceStats().liveQueryPools == 1U);

    // 3. CommandList: Offscreen RenderPasses, Barriers, FillBuffer, CopyBuffer, Timestamps
    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    // Valid ResetQueryPool & WriteTimestamp outside RenderPass
    IX_TEST_CHECK(cmd->ResetQueryPool(queryPool, 0, 4));
    IX_TEST_CHECK(!cmd->ResetQueryPool(queryPool, 0, 0));
    IX_TEST_CHECK(!cmd->ResetQueryPool(queryPool, 2, 3)); // Exceeds 4
    IX_TEST_CHECK(!cmd->ResetQueryPool(stalePool, 0, 2));
    IX_TEST_CHECK(cmd->WriteTimestamp(queryPool, 0, RhiPipelineStageFlags::TopOfPipe));
    IX_TEST_CHECK(!cmd->WriteTimestamp(queryPool, 4, RhiPipelineStageFlags::TopOfPipe)); // Out of range
    IX_TEST_CHECK(!cmd->WriteTimestamp(queryPool, 0, RhiPipelineStageFlags::None));
    IX_TEST_CHECK(!cmd->WriteTimestamp(stalePool, 0, RhiPipelineStageFlags::TopOfPipe));

    // Valid FillBuffer & CopyBuffer outside RenderPass
    IX_TEST_CHECK(cmd->FillBuffer(srcBuf, 0, 256, 0x0U));
    IX_TEST_CHECK(cmd->FillBuffer(srcBuf, 16, 64, 0xFFFFFFFFU));
    IX_TEST_CHECK(!cmd->FillBuffer(srcBuf, 2, 16, 0U));             // Unaligned offset
    IX_TEST_CHECK(!cmd->FillBuffer(srcBuf, 0, 14, 0U));             // Unaligned size
    IX_TEST_CHECK(!cmd->FillBuffer(srcBuf, 0, 0, 0U));              // Zero size
    IX_TEST_CHECK(!cmd->FillBuffer(srcBuf, 200, 64, 0U));           // Out of bounds
    IX_TEST_CHECK(!cmd->FillBuffer(noTransferBuf, 0, 16, 0U));      // Missing TransferDst
    IX_TEST_CHECK(!cmd->FillBuffer(staleBuf, 0, 16, 0U));           // Stale buffer

    IX_TEST_CHECK(cmd->CopyBuffer(srcBuf, 0, dstBuf, 0, 128));
    IX_TEST_CHECK(!cmd->CopyBuffer(srcBuf, 0, dstBuf, 0, 0));            // Zero size
    IX_TEST_CHECK(!cmd->CopyBuffer(srcBuf, 200, dstBuf, 0, 64));         // Src out of bounds
    IX_TEST_CHECK(!cmd->CopyBuffer(srcBuf, 0, dstBuf, 200, 64));         // Dst out of bounds
    IX_TEST_CHECK(!cmd->CopyBuffer(noTransferBuf, 0, dstBuf, 0, 16));    // Missing TransferSrc
    IX_TEST_CHECK(!cmd->CopyBuffer(srcBuf, 0, noTransferBuf, 0, 16));    // Missing TransferDst
    IX_TEST_CHECK(!cmd->CopyBuffer(staleBuf, 0, dstBuf, 0, 16));         // Stale src

    // Valid BufferBarrier & TextureBarrier outside RenderPass
    RhiBufferBarrier validBufBarrier{};
    validBufBarrier.buffer    = srcBuf;
    validBufBarrier.offset    = 0;
    validBufBarrier.size      = 0; // Remaining buffer
    validBufBarrier.srcStage  = RhiPipelineStageFlags::Transfer;
    validBufBarrier.srcAccess = RhiAccessFlags::TransferWrite;
    validBufBarrier.dstStage  = RhiPipelineStageFlags::ComputeShader;
    validBufBarrier.dstAccess = RhiAccessFlags::ShaderRead;
    const std::array<RhiBufferBarrier, 1> bufBarriers{validBufBarrier};
    IX_TEST_CHECK(cmd->BufferBarrier(bufBarriers));
    IX_TEST_CHECK(!cmd->BufferBarrier({})); // Empty span

    RhiBufferBarrier badBufBarrier = validBufBarrier;
    badBufBarrier.srcStage = RhiPipelineStageFlags::None;
    IX_TEST_CHECK(!cmd->BufferBarrier(std::array<RhiBufferBarrier, 1>{badBufBarrier}));
    badBufBarrier = validBufBarrier;
    badBufBarrier.offset = 256; // At end
    IX_TEST_CHECK(!cmd->BufferBarrier(std::array<RhiBufferBarrier, 1>{badBufBarrier}));

    RhiTextureBarrier validTexBarrier{};
    validTexBarrier.texture                    = csmDepth;
    validTexBarrier.oldLayout                  = RhiTextureLayout::Undefined;
    validTexBarrier.newLayout                  = RhiTextureLayout::DepthStencilAttachment;
    validTexBarrier.srcStage                   = RhiPipelineStageFlags::TopOfPipe;
    validTexBarrier.srcAccess                  = RhiAccessFlags::None;
    validTexBarrier.dstStage                   = RhiPipelineStageFlags::EarlyFragmentTests;
    validTexBarrier.dstAccess                  = RhiAccessFlags::DepthStencilAttachmentWrite;
    validTexBarrier.subresource.baseMipLevel   = 0;
    validTexBarrier.subresource.mipLevelCount  = kAllSubresources;
    validTexBarrier.subresource.baseArrayLayer = 0;
    validTexBarrier.subresource.arrayLayerCount = 4;
    const std::array<RhiTextureBarrier, 1> texBarriers{validTexBarrier};
    IX_TEST_CHECK(cmd->TextureBarrier(texBarriers));
    IX_TEST_CHECK(!cmd->TextureBarrier({})); // Empty span

    RhiTextureBarrier badTexBarrier = validTexBarrier;
    badTexBarrier.newLayout = RhiTextureLayout::Undefined;
    IX_TEST_CHECK(!cmd->TextureBarrier(std::array<RhiTextureBarrier, 1>{badTexBarrier}));
    badTexBarrier = validTexBarrier;
    badTexBarrier.subresource.baseArrayLayer  = 2;
    badTexBarrier.subresource.arrayLayerCount = 3; // 2 + 3 > 4
    IX_TEST_CHECK(!cmd->TextureBarrier(std::array<RhiTextureBarrier, 1>{badTexBarrier}));

    // Offscreen RenderPass rejections (must NOT open pass -> commands outside pass still work)
    {
        // Mixing swapchain + offscreen
        RhiRenderPassBeginDesc mixedRp{};
        mixedRp.swapchain                   = swapchain.get();
        mixedRp.colorAttachmentCount        = 1;
        mixedRp.colorAttachments[0].texture = hdrColor;
        mixedRp.renderWidth                 = 128;
        mixedRp.renderHeight                = 64;
        cmd->BeginRenderPass(mixedRp);
        IX_TEST_CHECK(cmd->BufferBarrier(bufBarriers)); // Succeeds only if pass was NOT opened

        // Mismatched mip dimensions (mip 2 of 128x64 is 32x16, not 64x32)
        RhiRenderPassBeginDesc badMipRp{};
        badMipRp.colorAttachmentCount         = 1;
        badMipRp.colorAttachments[0].texture  = hdrColor;
        badMipRp.colorAttachments[0].mipLevel = 2;
        badMipRp.renderWidth                  = 64;
        badMipRp.renderHeight                 = 32;
        cmd->BeginRenderPass(badMipRp);
        IX_TEST_CHECK(cmd->BufferBarrier(bufBarriers));

        // Missing ColorAttachment usage flag
        RhiRenderPassBeginDesc badUsageRp{};
        badUsageRp.colorAttachmentCount        = 1;
        badUsageRp.colorAttachments[0].texture = sampledOnly;
        badUsageRp.renderWidth                 = 128;
        badUsageRp.renderHeight                = 64;
        cmd->BeginRenderPass(badUsageRp);
        IX_TEST_CHECK(cmd->BufferBarrier(bufBarriers));
    }

    // Valid offscreen HDR + Depth pass (and verify forbidden commands inside RenderPass)
    RhiRenderPassBeginDesc hdrRp{};
    hdrRp.colorAttachmentCount        = 1;
    hdrRp.colorAttachments[0].texture = hdrColor;
    hdrRp.depthAttachment.texture     = csmDepth;
    hdrRp.depthAttachment.arrayLayer  = 0;
    hdrRp.renderWidth                 = 128;
    hdrRp.renderHeight                = 64;
    cmd->BeginRenderPass(hdrRp);
    cmd->SetDepthBias(1.25f, 0.0f, 1.75f);
    IX_TEST_CHECK(!cmd->BufferBarrier(bufBarriers));
    IX_TEST_CHECK(!cmd->TextureBarrier(texBarriers));
    IX_TEST_CHECK(!cmd->FillBuffer(srcBuf, 0, 16, 0U));
    IX_TEST_CHECK(!cmd->CopyBuffer(srcBuf, 0, dstBuf, 0, 16));
    IX_TEST_CHECK(!cmd->ResetQueryPool(queryPool, 0, 4));
    IX_TEST_CHECK(cmd->WriteTimestamp(queryPool, 1, RhiPipelineStageFlags::ColorAttachmentOutput));
    cmd->EndRenderPass();

    // Valid depth-only CSM pass targeting arrayLayer 2
    RhiRenderPassBeginDesc csmRp{};
    csmRp.depthAttachment.texture    = csmDepth;
    csmRp.depthAttachment.arrayLayer = 2;
    csmRp.depthAttachment.storeOp    = RhiStoreOp::Store;
    csmRp.renderWidth                = 128;
    csmRp.renderHeight               = 64;
    cmd->BeginRenderPass(csmRp);
    cmd->SetDepthBias(2.0f, 0.0f, 2.5f);
    cmd->EndRenderPass();

    // Valid Bloom mip > 0 offscreen pass (mip 2 of 128x64 == 32x16)
    RhiRenderPassBeginDesc bloomRp{};
    bloomRp.colorAttachmentCount         = 1;
    bloomRp.colorAttachments[0].texture  = hdrColor;
    bloomRp.colorAttachments[0].mipLevel = 2;
    bloomRp.renderWidth                  = 32;
    bloomRp.renderHeight                 = 16;
    cmd->BeginRenderPass(bloomRp);
    cmd->EndRenderPass();

    IX_TEST_CHECK(cmd->WriteTimestamp(queryPool, 2, RhiPipelineStageFlags::BottomOfPipe));
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd));

    // ResolveTimestampQueries valid & invalid cases
    std::array<u64, 4> timestamps{};
    IX_TEST_CHECK(device.ResolveTimestampQueries(queryPool, 0, 4, timestamps));
    IX_TEST_CHECK(timestamps[0] < timestamps[1] && timestamps[1] < timestamps[2] && timestamps[2] < timestamps[3]);
    IX_TEST_CHECK(!device.ResolveTimestampQueries(queryPool, 0, 0, timestamps));
    IX_TEST_CHECK(!device.ResolveTimestampQueries(queryPool, 2, 3, timestamps));
    IX_TEST_CHECK(!device.ResolveTimestampQueries(queryPool, 0, 4, std::span<u64>(timestamps.data(), 2)));
    IX_TEST_CHECK(!device.ResolveTimestampQueries(stalePool, 0, 2, timestamps));

    // Clean teardown & exact zero check across all 8 resource counters + allocatedGpuBytes
    device.DestroyQueryPool(queryPool);
    IX_TEST_CHECK(!device.ResolveTimestampQueries(queryPool, 0, 2, timestamps)); // Stale after destroy
    device.DestroyBuffer(noTransferBuf);
    device.DestroyBuffer(dstBuf);
    device.DestroyBuffer(srcBuf);
    device.DestroyTexture(sampledOnly);
    device.DestroyTexture(csmDepth);
    device.DestroyTexture(hdrColor);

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

void TestBlendWireframeAndDebugLabels(IRhiDevice& device) {
    IX_TEST_CHECK(device.GetGpuCapabilities().supportsWireframe);

    const std::array<u32, 4> fakeSpirv{kSpirvMagicNumber, 0x00010300U, 0U, 0U};
    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, fakeSpirv, "main", "BlendVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fakeSpirv, "main", "BlendFS"});
    IX_TEST_CHECK(vs.IsValid());
    IX_TEST_CHECK(fs.IsValid());

    RhiGraphicsPipelineDesc alphaDesc{};
    alphaDesc.vertexShader   = vs;
    alphaDesc.fragmentShader = fs;
    alphaDesc.colorFormat    = RhiFormat::BGRA8_SRGB;
    alphaDesc.blendMode      = RhiBlendMode::Alpha;
    alphaDesc.polygonMode    = RhiPolygonMode::Fill;
    const RhiPipelineHandle alphaPipe = device.CreateGraphicsPipeline(alphaDesc);
    IX_TEST_CHECK(alphaPipe.IsValid());

    RhiGraphicsPipelineDesc wireDesc = alphaDesc;
    wireDesc.blendMode               = RhiBlendMode::None;
    wireDesc.polygonMode             = RhiPolygonMode::Line;
    const RhiPipelineHandle wirePipe = device.CreateGraphicsPipeline(wireDesc);
    IX_TEST_CHECK(wirePipe.IsValid());

    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    // Safe handling of nullptr, empty name, nested labels, and extra EndDebugLabel
    cmd->BeginDebugLabel(nullptr);
    cmd->BeginDebugLabel("");
    cmd->EndDebugLabel();
    cmd->BeginDebugLabel("OuterPass", 0.2f, 0.6f, 1.0f, 1.0f);
    cmd->BeginDebugLabel("InnerOverlay", 0.9f, 0.4f, 0.8f, 1.0f);
    cmd->EndDebugLabel();
    cmd->EndDebugLabel();
    cmd->EndDebugLabel(); // Extra close must be safe no-op
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd));

    // Calls outside recording must be safe no-ops
    cmd->BeginDebugLabel("OutsideRecording");
    cmd->EndDebugLabel();

    device.DestroyPipeline(wirePipe);
    device.DestroyPipeline(alphaPipe);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0U);
}

void TestCompressedFormatsAndMipUploads(IRhiDevice& device) {
    // 1. Format predicates and block-rounded ComputeTextureMipSizeBytes
    IX_TEST_CHECK(!IsCompressedFormat(RhiFormat::RGBA8_SRGB));
    IX_TEST_CHECK(IsCompressedFormat(RhiFormat::BC7_SRGB));
    IX_TEST_CHECK(IsBcCompressedFormat(RhiFormat::BC7_UNORM));
    IX_TEST_CHECK(!IsAstcCompressedFormat(RhiFormat::BC7_SRGB));
    IX_TEST_CHECK(IsAstcCompressedFormat(RhiFormat::ASTC_4x4_SRGB));
    IX_TEST_CHECK(IsAstcCompressedFormat(RhiFormat::ASTC_6x6_UNORM));
    IX_TEST_CHECK(IsAstcCompressedFormat(RhiFormat::ASTC_8x8_SRGB));

    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::Unknown, 16U, 16U) == 0U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::RGBA8_SRGB, 0U, 16U) == 0U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::RGBA8_SRGB, 16U, 16U) == 1024U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::BC7_SRGB, 16U, 16U) == 256U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::BC7_UNORM, 6U, 6U) == 64U);  // 2x2 blocks * 16 B
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::BC7_SRGB, 1U, 1U) == 16U);   // 1x1 block * 16 B
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::ASTC_4x4_SRGB, 8U, 8U) == 64U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::ASTC_6x6_UNORM, 12U, 12U) == 64U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::ASTC_6x6_SRGB, 7U, 7U) == 64U);  // 2x2 blocks * 16 B
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::ASTC_8x8_SRGB, 16U, 16U) == 64U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::ASTC_8x8_UNORM, 1U, 1U) == 16U);

    // 2. Multi-mip BC7 & ASTC texture creation and UploadTextureMipData validation on NullRHI
    RhiTextureDesc bc7Desc{};
    bc7Desc.width       = 16U;
    bc7Desc.height      = 16U;
    bc7Desc.mipLevels   = 5U;
    bc7Desc.format      = RhiFormat::BC7_SRGB;
    bc7Desc.usage       = RhiTextureUsage::Sampled | RhiTextureUsage::TransferDst;
    bc7Desc.debugName   = "NullBc7MultiMip";
    const RhiTextureHandle bc7Tex = device.CreateTexture(bc7Desc);
    IX_TEST_CHECK(bc7Tex.IsValid());

    const usize gpuBytesBeforeUpload = device.GetResourceStats().allocatedGpuBytes;
    IX_TEST_CHECK(gpuBytesBeforeUpload == (256U + 64U + 16U + 16U + 16U));

    std::vector<u8> buf(256U, 0x5AU);
    IX_TEST_CHECK(device.UploadTextureMipData(bc7Tex, 0U, 0U, buf.data(), 256U));
    IX_TEST_CHECK(device.UploadTextureMipData(bc7Tex, 1U, 0U, buf.data(), 64U));
    IX_TEST_CHECK(device.UploadTextureMipData(bc7Tex, 2U, 0U, buf.data(), 16U));
    IX_TEST_CHECK(device.UploadTextureMipData(bc7Tex, 3U, 0U, buf.data(), 16U));
    IX_TEST_CHECK(device.UploadTextureMipData(bc7Tex, 4U, 0U, buf.data(), 16U));
    // Reject wrong byte count, out-of-range mip/layer, null data
    IX_TEST_CHECK(!device.UploadTextureMipData(bc7Tex, 0U, 0U, buf.data(), 64U));
    IX_TEST_CHECK(!device.UploadTextureMipData(bc7Tex, 5U, 0U, buf.data(), 16U));
    IX_TEST_CHECK(!device.UploadTextureMipData(bc7Tex, 0U, 1U, buf.data(), 256U));
    IX_TEST_CHECK(!device.UploadTextureMipData(bc7Tex, 0U, 0U, nullptr, 256U));
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == gpuBytesBeforeUpload);

    device.DestroyTexture(bc7Tex);
    IX_TEST_CHECK(!device.GetResourceStats().HasLeaks());
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == 0U);
}

void TestMeshShaderPipelineNullRhi(IRhiDevice& device) {
    IX_TEST_CHECK(device.GetGpuCapabilities().supportsMeshShaders);
    IX_TEST_CHECK(std::strcmp(ToString(RhiShaderStage::Task), "Task") == 0);
    IX_TEST_CHECK(std::strcmp(ToString(RhiShaderStage::Mesh), "Mesh") == 0);

    const std::array<u32, 4> fakeValidSpirv{kSpirvMagicNumber, 0x00010600U, 0U, 0U};
    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, fakeValidSpirv, "main", "NullVS"});
    const RhiShaderHandle ts = device.CreateShader(RhiShaderDesc{RhiShaderStage::Task, fakeValidSpirv, "main", "NullTS"});
    const RhiShaderHandle ms = device.CreateShader(RhiShaderDesc{RhiShaderStage::Mesh, fakeValidSpirv, "main", "NullMS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fakeValidSpirv, "main", "NullFS"});
    IX_TEST_CHECK(vs.IsValid() && ts.IsValid() && ms.IsValid() && fs.IsValid());

    RhiDescriptorSetLayoutDesc setLayoutDesc{};
    setLayoutDesc.bindingCount = 2U;
    setLayoutDesc.bindings[0]  = RhiDescriptorBinding{
        0U, RhiDescriptorType::UniformBuffer, 1U,
        RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh | RhiShaderStageFlags::Fragment
    };
    setLayoutDesc.bindings[1]  = RhiDescriptorBinding{
        5U, RhiDescriptorType::StorageBuffer, 1U,
        RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh
    };
    const RhiDescriptorSetLayoutHandle setLayout = device.CreateDescriptorSetLayout(setLayoutDesc);
    const RhiDescriptorSetHandle       set       = device.CreateDescriptorSet(setLayout);
    IX_TEST_CHECK(setLayout.IsValid() && set.IsValid());

    const std::array<RhiDescriptorSetLayoutHandle, 1> layouts{setLayout};
    const std::array<RhiPushConstantRange, 1> pushRanges{{
        {RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh, 0U, 16U}
    }};

    // Reject wrong shader stages and missing required meshShader
    {
        RhiMeshPipelineDesc bad{};
        bad.meshShader     = vs; // Wrong stage: Vertex instead of Mesh
        bad.fragmentShader = fs;
        bad.colorFormat    = RhiFormat::RGBA16_FLOAT;
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());

        bad.meshShader = ms;
        bad.taskShader = vs; // Wrong stage: Vertex instead of Task
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());

        bad.taskShader     = ts;
        bad.fragmentShader = {}; // Missing fragment shader for color pass
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());

        bad.meshShader = {}; // Missing required meshShader
        bad.colorFormat = RhiFormat::Unknown;
        bad.depthFormat = RhiFormat::D32_FLOAT;
        IX_TEST_CHECK(!device.CreateMeshPipeline(bad).IsValid());
    }

    // Valid color+depth mesh pipeline (task + mesh + frag) and depth-only mesh pipeline (task + mesh)
    RhiMeshPipelineDesc colorDesc{};
    colorDesc.taskShader           = ts;
    colorDesc.meshShader           = ms;
    colorDesc.fragmentShader       = fs;
    colorDesc.descriptorSetLayouts = layouts;
    colorDesc.pushConstantRanges   = pushRanges;
    colorDesc.colorFormat          = RhiFormat::RGBA16_FLOAT;
    colorDesc.depthFormat          = RhiFormat::D32_FLOAT;
    colorDesc.depthTestEnable      = true;
    colorDesc.depthWriteEnable     = false;
    colorDesc.depthCompareOp       = RhiCompareOp::Equal;
    colorDesc.debugName            = "NullMeshColorPipe";
    const RhiPipelineHandle colorPipe = device.CreateMeshPipeline(colorDesc);
    IX_TEST_CHECK(colorPipe.IsValid());

    RhiMeshPipelineDesc depthDesc{};
    depthDesc.taskShader           = ts;
    depthDesc.meshShader           = ms;
    depthDesc.descriptorSetLayouts = layouts;
    depthDesc.pushConstantRanges   = pushRanges;
    depthDesc.colorFormat          = RhiFormat::Unknown;
    depthDesc.depthFormat          = RhiFormat::D32_FLOAT;
    depthDesc.depthTestEnable      = true;
    depthDesc.depthWriteEnable     = true;
    depthDesc.depthCompareOp       = RhiCompareOp::Less;
    depthDesc.debugName            = "NullMeshDepthPipe";
    const RhiPipelineHandle depthPipe = device.CreateMeshPipeline(depthDesc);
    IX_TEST_CHECK(depthPipe.IsValid());
    IX_TEST_CHECK(device.GetResourceStats().livePipelines == 2U);

    // Record DrawMeshTasks inside an offscreen depth-only render pass
    const RhiTextureHandle depthTex = device.CreateTexture(RhiTextureDesc{
        64U, 64U, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::DepthStencil, "NullMeshDepthTex"
    });
    IX_TEST_CHECK(depthTex.IsValid());

    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);
    RhiRenderPassBeginDesc rp{};
    rp.depthAttachment.texture    = depthTex;
    rp.depthAttachment.loadOp     = RhiLoadOp::Clear;
    rp.depthAttachment.storeOp    = RhiStoreOp::DontCare;
    rp.depthAttachment.clearDepth = 1.0f;
    rp.renderWidth                = 64U;
    rp.renderHeight               = 64U;
    cmd->BeginRenderPass(rp);
    cmd->SetViewport(RhiViewport{0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f});
    cmd->SetScissor(RhiRect2D{0, 0, 64U, 64U});
    cmd->BindPipeline(depthPipe);
    IX_TEST_CHECK(cmd->BindDescriptorSet(0U, depthPipe, set));
    const std::array<u32, 4> pushData{0U, 0U, 0U, 0U};
    IX_TEST_CHECK(cmd->PushConstants(depthPipe, RhiShaderStageFlags::Task | RhiShaderStageFlags::Mesh, 0U, 16U, pushData.data()));
    cmd->DrawMeshTasks(2U, 1U, 1U);
    cmd->EndRenderPass();
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));

    device.WaitIdle();
    device.DestroyTexture(depthTex);
    device.DestroyPipeline(depthPipe);
    device.DestroyPipeline(colorPipe);
    device.DestroyDescriptorSet(set);
    device.DestroyDescriptorSetLayout(setLayout);
    device.DestroyShader(fs);
    device.DestroyShader(ms);
    device.DestroyShader(ts);
    device.DestroyShader(vs);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestTextureReadbackContractNullRhi(IRhiDevice& device) {
    const RhiTextureHandle validTex = device.CreateTexture(RhiTextureDesc{
        8U, 4U, 1U, RhiFormat::RGBA8_UNORM,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "NullReadbackValid"
    });
    const RhiTextureHandle noTransferSrcTex = device.CreateTexture(RhiTextureDesc{
        8U, 4U, 1U, RhiFormat::RGBA8_UNORM,
        RhiTextureUsage::Sampled,
        "NullReadbackNoTransferSrc"
    });
    const RhiTextureHandle depthTex = device.CreateTexture(RhiTextureDesc{
        8U, 4U, 1U, RhiFormat::D32_FLOAT,
        RhiTextureUsage::DepthStencil | RhiTextureUsage::TransferSrc,
        "NullReadbackDepth"
    });
    const RhiTextureHandle bc7Tex = device.CreateTexture(RhiTextureDesc{
        8U, 8U, 1U, RhiFormat::BC7_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "NullReadbackBc7"
    });
    const RhiTextureHandle astcTex = device.CreateTexture(RhiTextureDesc{
        12U, 12U, 1U, RhiFormat::ASTC_6x6_SRGB,
        RhiTextureUsage::Sampled | RhiTextureUsage::TransferSrc,
        "NullReadbackAstc"
    });
    IX_TEST_CHECK(validTex.IsValid() && noTransferSrcTex.IsValid() && depthTex.IsValid() &&
                  bc7Tex.IsValid() && astcTex.IsValid());

    std::vector<u8> buf(8U * 4U * 4U, 0x00U);
    IX_TEST_CHECK(device.ReadbackTextureData(validTex, buf.data(), buf.size(), RhiTextureLayout::ShaderReadOnly));
    bool allFillPattern = true;
    for (const u8 b : buf) {
        if (b != 0x40U) {
            allFillPattern = false;
            break;
        }
    }
    IX_TEST_CHECK(allFillPattern);

    // Rejections: missing TransferSrc, depth, compressed BC7/ASTC, null/undersized buffer, stale handle
    IX_TEST_CHECK(!device.ReadbackTextureData(noTransferSrcTex, buf.data(), buf.size()));
    IX_TEST_CHECK(!device.ReadbackTextureData(depthTex, buf.data(), buf.size()));
    IX_TEST_CHECK(!device.ReadbackTextureData(bc7Tex, buf.data(), buf.size()));
    IX_TEST_CHECK(!device.ReadbackTextureData(astcTex, buf.data(), buf.size()));
    IX_TEST_CHECK(!device.ReadbackTextureData(validTex, nullptr, buf.size()));
    IX_TEST_CHECK(!device.ReadbackTextureData(validTex, buf.data(), buf.size() - 4U));

    device.DestroyTexture(validTex);
    IX_TEST_CHECK(!device.ReadbackTextureData(validTex, buf.data(), buf.size()));
    device.DestroyTexture(noTransferSrcTex);
    device.DestroyTexture(depthTex);
    device.DestroyTexture(bc7Tex);
    device.DestroyTexture(astcTex);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

void TestIndirectDrawAndR32FloatNullRhi(IRhiDevice& device) {
    // 1. ABI layout contracts for indirect draw command structs
    static_assert(sizeof(RhiDrawIndexedIndirectCommand) == 20 &&
                  alignof(RhiDrawIndexedIndirectCommand) == 4 &&
                  std::is_trivially_copyable_v<RhiDrawIndexedIndirectCommand>);
    static_assert(sizeof(RhiDrawMeshTasksIndirectCommand) == 12 &&
                  alignof(RhiDrawMeshTasksIndirectCommand) == 4 &&
                  std::is_trivially_copyable_v<RhiDrawMeshTasksIndirectCommand>);

    IX_TEST_CHECK(device.GetGpuCapabilities().supportsDrawIndirectCount);
    IX_TEST_CHECK(std::strcmp(ToString(RhiFormat::R32_FLOAT), "R32_FLOAT") == 0);
    IX_TEST_CHECK(!IsCompressedFormat(RhiFormat::R32_FLOAT));
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::R32_FLOAT, 16U, 16U) == 1024U);
    IX_TEST_CHECK(ComputeTextureMipSizeBytes(RhiFormat::R32_FLOAT, 8U, 8U) == 256U);

    // 2. R32_FLOAT multi-mip texture creation, upload, readback, and per-mip descriptors
    RhiTextureDesc hizDesc{};
    hizDesc.width     = 16U;
    hizDesc.height    = 16U;
    hizDesc.mipLevels = 4U; // 16x16 + 8x8 + 4x4 + 2x2 = 340 px * 4 B = 1360 B
    hizDesc.format    = RhiFormat::R32_FLOAT;
    hizDesc.usage     = RhiTextureUsage::Sampled | RhiTextureUsage::Storage |
                        RhiTextureUsage::TransferSrc | RhiTextureUsage::TransferDst;
    hizDesc.debugName = "NullHiZR32";
    const RhiTextureHandle hizTex = device.CreateTexture(hizDesc);
    IX_TEST_CHECK(hizTex.IsValid());
    const usize expectedHizBytes = (16U * 16U + 8U * 8U + 4U * 4U + 2U * 2U) * 4U;
    IX_TEST_CHECK(device.GetResourceStats().allocatedGpuBytes == expectedHizBytes);

    std::vector<f32> mip0Data(16U * 16U, 0.5f);
    std::vector<f32> mip1Data(8U * 8U, 0.25f);
    IX_TEST_CHECK(device.UploadTextureData(hizTex, mip0Data.data(), mip0Data.size() * sizeof(f32), 16U, 16U, RhiFormat::R32_FLOAT));
    IX_TEST_CHECK(device.UploadTextureMipData(hizTex, 1U, 0U, mip1Data.data(), mip1Data.size() * sizeof(f32)));

    std::vector<u8> readbackBuf(16U * 16U * sizeof(f32), 0U);
    IX_TEST_CHECK(device.ReadbackTextureData(hizTex, readbackBuf.data(), readbackBuf.size(), RhiTextureLayout::ShaderReadOnly));
    IX_TEST_CHECK(readbackBuf[0] == 0x40U && readbackBuf.back() == 0x40U);

    const RhiTextureHandle depthTex = device.CreateTexture(RhiTextureDesc{
        16U, 16U, 1U, RhiFormat::D32_FLOAT, RhiTextureUsage::DepthStencil | RhiTextureUsage::Sampled, "NullHiZDepth"
    });
    const RhiSamplerHandle sampler = device.CreateSampler(RhiSamplerDesc{});
    IX_TEST_CHECK(depthTex.IsValid() && sampler.IsValid());

    RhiDescriptorSetLayoutDesc hizLayoutDesc{};
    hizLayoutDesc.bindingCount = 2U;
    hizLayoutDesc.bindings[0]  = RhiDescriptorBinding{0U, RhiDescriptorType::CombinedImageSampler, 1U, RhiShaderStageFlags::Compute};
    hizLayoutDesc.bindings[1]  = RhiDescriptorBinding{1U, RhiDescriptorType::StorageImage, 1U, RhiShaderStageFlags::Compute};
    const RhiDescriptorSetLayoutHandle hizLayout = device.CreateDescriptorSetLayout(hizLayoutDesc);
    const RhiDescriptorSetHandle       hizSet    = device.CreateDescriptorSet(hizLayout);
    IX_TEST_CHECK(hizLayout.IsValid() && hizSet.IsValid());

    RhiDescriptorWrite wSampled{};
    wSampled.set           = hizSet;
    wSampled.binding       = 0U;
    wSampled.type          = RhiDescriptorType::CombinedImageSampler;
    wSampled.texture       = depthTex;
    wSampled.sampler       = sampler;
    wSampled.mipLevel      = 0U;
    wSampled.mipLevelCount = 1U;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wSampled));

    wSampled.texture       = hizTex;
    wSampled.mipLevel      = 1U;
    wSampled.mipLevelCount = 1U;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wSampled));

    wSampled.mipLevel      = 2U;
    wSampled.mipLevelCount = 3U; // 2 + 3 > 4 mips -> rejected
    IX_TEST_CHECK(!device.UpdateDescriptorSet(wSampled));

    RhiDescriptorWrite wStorage{};
    wStorage.set           = hizSet;
    wStorage.binding       = 1U;
    wStorage.type          = RhiDescriptorType::StorageImage;
    wStorage.texture       = hizTex;
    wStorage.mipLevel      = 2U;
    wStorage.mipLevelCount = 1U;
    IX_TEST_CHECK(device.UpdateDescriptorSet(wStorage));

    wStorage.mipLevelCount = 2U; // StorageImage only allows 1 mip
    IX_TEST_CHECK(!device.UpdateDescriptorSet(wStorage));

    // 3. Indirect draw validation (Graphics + Mesh pipelines)
    const std::array<u32, 4> fakeValidSpirv{kSpirvMagicNumber, 0x00010600U, 0U, 0U};
    const RhiShaderHandle vs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Vertex, fakeValidSpirv, "main", "IndVS"});
    const RhiShaderHandle fs = device.CreateShader(RhiShaderDesc{RhiShaderStage::Fragment, fakeValidSpirv, "main", "IndFS"});
    const RhiShaderHandle ts = device.CreateShader(RhiShaderDesc{RhiShaderStage::Task, fakeValidSpirv, "main", "IndTS"});
    const RhiShaderHandle ms = device.CreateShader(RhiShaderDesc{RhiShaderStage::Mesh, fakeValidSpirv, "main", "IndMS"});
    IX_TEST_CHECK(vs.IsValid() && fs.IsValid() && ts.IsValid() && ms.IsValid());

    RhiGraphicsPipelineDesc gfxDesc{};
    gfxDesc.vertexShader   = vs;
    gfxDesc.fragmentShader = fs;
    gfxDesc.colorFormat    = RhiFormat::RGBA8_UNORM;
    const RhiPipelineHandle gfxPipe = device.CreateGraphicsPipeline(gfxDesc);

    RhiMeshPipelineDesc meshDesc{};
    meshDesc.taskShader     = ts;
    meshDesc.meshShader     = ms;
    meshDesc.fragmentShader = fs;
    meshDesc.colorFormat    = RhiFormat::RGBA8_UNORM;
    const RhiPipelineHandle meshPipe = device.CreateMeshPipeline(meshDesc);
    IX_TEST_CHECK(gfxPipe.IsValid() && meshPipe.IsValid());

    const RhiTextureHandle colorTarget = device.CreateTexture(RhiTextureDesc{
        32U, 32U, 1U, RhiFormat::RGBA8_UNORM, RhiTextureUsage::ColorAttachment, "NullIndTarget"
    });
    const RhiBufferHandle indirectBuf = device.CreateBuffer(RhiBufferDesc{
        64U, RhiBufferUsage::Indirect | RhiBufferUsage::Storage | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "NullIndirectBuf"
    });
    const RhiBufferHandle countBuf = device.CreateBuffer(RhiBufferDesc{
        16U, RhiBufferUsage::Indirect | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly, "NullCountBuf"
    });
    const RhiBufferHandle nonIndirectBuf = device.CreateBuffer(RhiBufferDesc{
        64U, RhiBufferUsage::Storage, RhiMemoryUsage::GpuOnly, "NullNonIndirectBuf"
    });
    IX_TEST_CHECK(colorTarget.IsValid() && indirectBuf.IsValid() && countBuf.IsValid() && nonIndirectBuf.IsValid());

    IRhiCommandList* cmd = device.BeginCommandList();
    IX_TEST_CHECK(cmd != nullptr);

    // Outside render pass -> cleanly ignored (must not crash or corrupt command list state)
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 1U);
    cmd->DrawIndexedIndirectCount(indirectBuf, 0U, countBuf, 0U, 1U);
    cmd->DrawMeshTasksIndirect(indirectBuf, 0U, 1U);
    cmd->DrawMeshTasksIndirectCount(indirectBuf, 0U, countBuf, 0U, 1U);

    RhiRenderPassBeginDesc rp{};
    rp.colorAttachmentCount        = 1U;
    rp.colorAttachments[0].texture = colorTarget;
    rp.renderWidth                 = 32U;
    rp.renderHeight                = 32U;
    cmd->BeginRenderPass(rp);

    // Graphics pipeline bound: valid DrawIndexedIndirect / DrawIndexedIndirectCount + invalid rejections
    cmd->BindPipeline(gfxPipe);
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 2U);
    cmd->DrawIndexedIndirectCount(indirectBuf, 0U, countBuf, 0U, 2U);
    // Rejections (missing Indirect flag, misaligned offset/stride, too-small stride, OOB, wrong pipeline type)
    cmd->DrawIndexedIndirect(nonIndirectBuf, 0U, 1U);
    cmd->DrawIndexedIndirect(indirectBuf, 2U, 1U);
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 1U, 22U);
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 1U, 16U);
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 0U);
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 4U); // 4 * 20 > 64
    cmd->DrawIndexedIndirectCount(indirectBuf, 0U, nonIndirectBuf, 0U, 2U);
    cmd->DrawIndexedIndirectCount(indirectBuf, 0U, countBuf, 2U, 2U);
    cmd->DrawIndexedIndirectCount(indirectBuf, 0U, countBuf, 16U, 2U);
    cmd->DrawMeshTasksIndirect(indirectBuf, 0U, 1U);              // Incompatible pipeline (non-mesh)
    cmd->DrawMeshTasksIndirectCount(indirectBuf, 0U, countBuf, 0U, 1U);

    // Mesh pipeline bound: valid DrawMeshTasksIndirect / DrawMeshTasksIndirectCount + invalid rejections
    cmd->BindPipeline(meshPipe);
    cmd->DrawMeshTasksIndirect(indirectBuf, 0U, 3U);
    cmd->DrawMeshTasksIndirectCount(indirectBuf, 0U, countBuf, 0U, 3U);
    cmd->DrawIndexedIndirect(indirectBuf, 0U, 1U); // Incompatible pipeline (mesh)
    cmd->DrawMeshTasksIndirect(indirectBuf, 0U, 1U, 8U);  // Stride < 12
    cmd->DrawMeshTasksIndirect(indirectBuf, 0U, 6U);      // 6 * 12 > 64
    cmd->DrawMeshTasksIndirectCount(indirectBuf, 0U, nonIndirectBuf, 0U, 2U);

    cmd->EndRenderPass();
    IX_TEST_CHECK(cmd->End());
    IX_TEST_CHECK(device.SubmitCommandList(cmd, nullptr, 0U));

    device.WaitIdle();
    device.DestroyBuffer(nonIndirectBuf);
    device.DestroyBuffer(countBuf);
    device.DestroyBuffer(indirectBuf);
    device.DestroyTexture(colorTarget);
    device.DestroyPipeline(meshPipe);
    device.DestroyPipeline(gfxPipe);
    device.DestroyShader(ms);
    device.DestroyShader(ts);
    device.DestroyShader(fs);
    device.DestroyShader(vs);
    device.DestroyDescriptorSet(hizSet);
    device.DestroyDescriptorSetLayout(hizLayout);
    device.DestroySampler(sampler);
    device.DestroyTexture(depthTex);
    device.DestroyTexture(hizTex);

    const RhiResourceStats stats = device.GetResourceStats();
    IX_TEST_CHECK(!stats.HasLeaks());
    IX_TEST_CHECK(stats.allocatedGpuBytes == 0U);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion RHI Agnostic Interface & NullRHI test suite...");

    RhiDeviceDesc desc{};
    desc.preferredBackend = RhiBackend::Null;
    auto device = CreateRhiDevice(desc);
    IX_TEST_CHECK(device != nullptr);
    if (device != nullptr) {
        IX_TEST_CHECK(device->GetBackend() == RhiBackend::Null);
        IX_TEST_CHECK(!device->GetGpuCapabilities().probed);
        TestHandleLifecycleAndStaleProtection(*device);
        TestShadersTexturesPipelinesAndCommands(*device);
        TestAbiLayoutAndDepthDefaults();
        TestSamplersAndTextureUpload(*device);
        TestDescriptorsAndUpdates(*device);
        TestPipelineDescriptorsPushConstantsAndCommands(*device);
        TestSwapchainDepthAndRenderPassGuard(*device);
        TestM5AbiFormatsAndTextures(*device);
        TestReadbackBindlessAndStorageImages(*device);
        TestDepthOnlyAndComputePipelines(*device);
        TestOffscreenPassesBarriersTransfersAndTimestamps(*device);
        TestBlendWireframeAndDebugLabels(*device);
        TestCompressedFormatsAndMipUploads(*device);
        TestMeshShaderPipelineNullRhi(*device);
        TestTextureReadbackContractNullRhi(*device);
        TestIndirectDrawAndR32FloatNullRhi(*device);
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RHI NULL TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RHI NULL TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}