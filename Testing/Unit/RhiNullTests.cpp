#include "ixion/core/Log.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>
#include <limits>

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
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RHI NULL TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RHI NULL TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}