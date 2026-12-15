#include "ixion/core/Log.h"
#include "ixion/rhi/IRhiDevice.h"

#include <array>
#include <cstdio>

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
    }

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL RHI NULL TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "RHI NULL TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}