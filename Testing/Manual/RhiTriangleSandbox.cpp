#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/platform/Window.h"
#include "ixion/rhi/IRhiDevice.h"
#include "ixion/tools/ShaderCompiler.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <thread>

using namespace ixion;
using namespace ixion::tools;

namespace {

struct TriangleVertex {
    f32 pos[2];
    f32 color[3];
};

} // namespace

int main() {
    IX_LOG_INFO("RhiTriangle", "Starting Ixion RHI Triangle Sandbox (zero raw vk* calls)...");

    WindowDesc winDesc{};
    winDesc.title     = "Ixion Engine - First RHI Triangle (Resize/Minimize test, ESC to exit)";
    winDesc.width     = 1280;
    winDesc.height    = 720;
    winDesc.resizable = true;
    winDesc.headless  = false;

    auto window = CreatePlatformWindow(winDesc);
    if (!window) {
        IX_LOG_ERROR("RhiTriangle", "Failed to create SDL3 window.");
        return 1;
    }

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = RhiBackend::Vulkan;
    devDesc.appName           = "Ixion RHI Triangle Sandbox";
    devDesc.enableValidation  = true;
    devDesc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(devDesc);
    if (!device) {
        IX_LOG_ERROR("RhiTriangle", "Failed to create RHI Vulkan device.");
        return 1;
    }

    HardwareCapabilities hw = ProbeHardwareCapabilities();
    hw.gpu                  = device->GetGpuCapabilities();
    const TierPolicy policy = ResolveTierPolicy(hw, TierConfigOverride{});
    LogCapabilitiesSummary(hw, policy);

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle    = window->GetNativeHandle();
    scDesc.width           = window->GetWidth();
    scDesc.height          = window->GetHeight();
    scDesc.presentMode     = RhiPresentMode::Mailbox;
    scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;

    auto swapchain = device->CreateSwapchain(scDesc);
    if (!swapchain) {
        IX_LOG_ERROR("RhiTriangle", "Failed to create RHI swapchain.");
        return 1;
    }

    // 1. Compile GLSL -> SPIR-V through Ixion::ShaderCompiler
    const std::filesystem::path shaderDir(IXION_SHADER_SOURCE_DIR);
    ShaderCompileOptions compileOpts{};
    const ShaderCompileResult vertRes = ShaderCompiler::CompileGlslFileToSpirv(
        shaderDir / "rhi_test.vert", ShaderStage::Vertex, compileOpts);
    const ShaderCompileResult fragRes = ShaderCompiler::CompileGlslFileToSpirv(
        shaderDir / "rhi_test.frag", ShaderStage::Fragment, compileOpts);

    if (!vertRes.success || !fragRes.success) {
        IX_LOG_ERROR("RhiTriangle", "Shader compilation failed.\nVS: %s\nFS: %s",
                     vertRes.errorMessage.c_str(), fragRes.errorMessage.c_str());
        return 1;
    }

    // 2. Create Shader Modules & Graphics Pipeline (CCW + Back-face culling)
    const RhiShaderHandle vs = device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Vertex, vertRes.spirv, "main", "TriangleVS"
    });
    const RhiShaderHandle fs = device->CreateShader(RhiShaderDesc{
        RhiShaderStage::Fragment, fragRes.spirv, "main", "TriangleFS"
    });
    if (!vs.IsValid() || !fs.IsValid()) {
        IX_LOG_ERROR("RhiTriangle", "Failed to create RHI shaders.");
        return 1;
    }

    const std::array<RhiVertexBinding, 1> bindings{{
        {0, static_cast<u32>(sizeof(TriangleVertex)), false}
    }};
    const std::array<RhiVertexAttribute, 2> attributes{{
        {0, 0, RhiFormat::R32G32_FLOAT, 0},
        {1, 0, RhiFormat::R32G32B32_FLOAT, static_cast<u32>(offsetof(TriangleVertex, color))}
    }};

    RhiGraphicsPipelineDesc pipeDesc{};
    pipeDesc.vertexShader     = vs;
    pipeDesc.fragmentShader   = fs;
    pipeDesc.vertexBindings   = bindings;
    pipeDesc.vertexAttributes = attributes;
    pipeDesc.topology         = RhiPrimitiveTopology::TriangleList;
    pipeDesc.cullMode         = RhiCullMode::Back;
    pipeDesc.frontFace        = RhiFrontFace::CounterClockwise;
    pipeDesc.colorFormat      = swapchain->GetFormat();
    pipeDesc.depthFormat      = RhiFormat::Unknown;
    pipeDesc.debugName        = "TrianglePipeline";

    const RhiPipelineHandle pipeline = device->CreateGraphicsPipeline(pipeDesc);
    if (!pipeline.IsValid()) {
        IX_LOG_ERROR("RhiTriangle", "Failed to create RHI graphics pipeline.");
        device->DestroyShader(fs);
        device->DestroyShader(vs);
        return 1;
    }

    // 3. Upload CCW Triangle Vertex Buffer via VMA (staging on discrete GPUs, direct on UMA)
    // Vulkan NDC (+Y down): Top -> Bottom-Left -> Bottom-Right is Counter-Clockwise
    const std::array<TriangleVertex, 3> vertices{{
        {{ 0.0f, -0.55f}, {0.95f, 0.25f, 0.15f}},
        {{-0.55f, 0.55f}, {0.15f, 0.90f, 0.35f}},
        {{ 0.55f, 0.55f}, {0.15f, 0.45f, 0.98f}}
    }};

    const RhiBufferHandle vertexBuffer = device->CreateBuffer(RhiBufferDesc{
        sizeof(vertices),
        RhiBufferUsage::Vertex | RhiBufferUsage::TransferDst,
        RhiMemoryUsage::GpuOnly,
        "TriangleVB"
    });
    if (!vertexBuffer.IsValid() || !device->UploadBufferData(vertexBuffer, vertices.data(), sizeof(vertices), 0)) {
        IX_LOG_ERROR("RhiTriangle", "Failed to create or upload triangle vertex buffer.");
        device->DestroyBuffer(vertexBuffer);
        device->DestroyPipeline(pipeline);
        device->DestroyShader(fs);
        device->DestroyShader(vs);
        return 1;
    }

    InputState input{};
    bool needsResize     = false;
    u64  presentedFrames = 0;

    while (window->IsOpen()) {
        window->PollEvents(input);

        if (input.IsKeyPressed(KeyCode::Escape)) {
            window->RequestClose();
            break;
        }

        if (window->ConsumeResizedFlag()) {
            needsResize = true;
        }

        if (window->IsMinimized() || window->GetWidth() == 0 || window->GetHeight() == 0) {
            (void)swapchain->Resize(0, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (needsResize) {
            const RhiResult r = swapchain->Resize(window->GetWidth(), window->GetHeight());
            if (r == RhiResult::Minimized) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (r == RhiResult::Error) {
                IX_LOG_ERROR("RhiTriangle", "Swapchain resize failed.");
                break;
            }
            needsResize = false;
        }

        u32 imageIndex = 0;
        const RhiResult acquireRes = swapchain->AcquireNextImage(imageIndex);
        if (acquireRes == RhiResult::Minimized) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (acquireRes == RhiResult::OutOfDate) {
            needsResize = true;
            continue;
        }
        if (acquireRes == RhiResult::Error) {
            IX_LOG_ERROR("RhiTriangle", "AcquireNextImage failed.");
            break;
        }

        IRhiCommandList* cmd = device->BeginCommandList();
        if (cmd == nullptr) {
            IX_LOG_ERROR("RhiTriangle", "BeginCommandList failed.");
            break;
        }

        RhiRenderPassBeginDesc rp{};
        rp.swapchain           = swapchain.get();
        rp.swapchainImageIndex = imageIndex;
        rp.colorLoadOp         = RhiLoadOp::Clear;
        rp.colorStoreOp        = RhiStoreOp::Store;
        rp.clearColor          = RhiClearColor{0.06f, 0.08f, 0.11f, 1.0f};

        cmd->BeginRenderPass(rp);
        cmd->SetViewport(RhiViewport{
            0.0f, 0.0f,
            static_cast<f32>(swapchain->GetWidth()),
            static_cast<f32>(swapchain->GetHeight()),
            0.0f, 1.0f
        });
        cmd->SetScissor(RhiRect2D{0, 0, swapchain->GetWidth(), swapchain->GetHeight()});
        cmd->BindPipeline(pipeline);
        cmd->BindVertexBuffer(0, vertexBuffer, 0);
        cmd->Draw(3, 1, 0, 0);
        cmd->EndRenderPass();

        if (!cmd->End() || !device->SubmitCommandList(cmd, swapchain.get(), imageIndex)) {
            IX_LOG_ERROR("RhiTriangle", "CommandList End or Submit failed.");
            break;
        }

        const RhiResult presentRes = swapchain->Present(imageIndex);
        if (presentRes == RhiResult::OutOfDate || presentRes == RhiResult::Suboptimal ||
            acquireRes == RhiResult::Suboptimal) {
            needsResize = true;
        } else if (presentRes == RhiResult::Error) {
            IX_LOG_ERROR("RhiTriangle", "Present failed.");
            break;
        }

        ++presentedFrames;
    }

    // Strict clean teardown & leak verification
    device->WaitIdle();
    device->DestroyBuffer(vertexBuffer);
    device->DestroyPipeline(pipeline);
    device->DestroyShader(fs);
    device->DestroyShader(vs);

    const RhiResourceStats stats = device->GetResourceStats();
    IX_LOG_INFO("RhiTriangle", "Closed cleanly after %llu frames | liveLeaks=%s | gpuBytes=%zu",
                static_cast<unsigned long long>(presentedFrames),
                stats.HasLeaks() ? "YES" : "NO",
                stats.allocatedGpuBytes);

    swapchain.reset();
    device.reset();
    window.reset();
    return stats.HasLeaks() ? 1 : 0;
}