#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"
#include "ixion/platform/Window.h"
#include "ixion/rhi/IRhiDevice.h"

#include <chrono>
#include <cstring>
#include <thread>

using namespace ixion;

int main(int argc, char** argv) {
    bool headless    = false;
    bool enableDepth = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (std::strcmp(argv[i], "--depth") == 0) {
            enableDepth = true;
        }
    }

    HardwareCapabilities hw = ProbeHardwareCapabilities();
    TierConfigOverride tierOverride{};
    (void)ParseTierOverrideFromArgs(argc, argv, tierOverride);

    WindowDesc winDesc{};
    winDesc.title     = "Ixion RHI Vulkan Swapchain Sandbox (Resize/Minimize test, ESC to exit)";
    winDesc.width     = 960;
    winDesc.height    = 540;
    winDesc.resizable = true;
    winDesc.headless  = headless;

    auto window = CreatePlatformWindow(winDesc);
    if (!window) {
        IX_LOG_ERROR("RhiSandbox", "Failed to create platform window.");
        return 1;
    }

    RhiDeviceDesc devDesc{};
    devDesc.preferredBackend  = headless ? RhiBackend::Null : RhiBackend::Vulkan;
    devDesc.appName           = "Ixion RHI Vulkan Sandbox";
    devDesc.enableValidation  = true;
    devDesc.preferDiscreteGpu = true;

    auto device = CreateRhiDevice(devDesc);
    if (!device) {
        IX_LOG_ERROR("RhiSandbox", "Failed to create RHI device.");
        return 1;
    }

    // Feed real GPU capabilities back into Core/Capabilities and re-resolve TierPolicy
    hw.gpu = device->GetGpuCapabilities();
    const TierPolicy policy = ResolveTierPolicy(hw, tierOverride);
    LogCapabilitiesSummary(hw, policy);

    RhiSwapchainDesc scDesc{};
    scDesc.windowHandle         = window->GetNativeHandle();
    scDesc.width                = window->GetWidth();
    scDesc.height               = window->GetHeight();
    scDesc.presentMode          = RhiPresentMode::Mailbox;
    scDesc.preferredFormat      = RhiFormat::BGRA8_SRGB;
    scDesc.enableDepth          = enableDepth;
    scDesc.preferredDepthFormat = RhiFormat::D32_FLOAT;

    auto swapchain = device->CreateSwapchain(scDesc);
    if (!swapchain) {
        IX_LOG_ERROR("RhiSandbox", "Failed to create RHI swapchain.");
        return 1;
    }

    IX_LOG_INFO("RhiSandbox", "Swapchain depth=%s (format=%s).",
                swapchain->HasDepthBuffer() ? "ON" : "OFF",
                ToString(swapchain->GetDepthFormat()));

    InputState input{};
    bool needsResize   = false;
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
            const RhiResult resizeRes = swapchain->Resize(window->GetWidth(), window->GetHeight());
            if (resizeRes == RhiResult::Minimized) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (resizeRes == RhiResult::Error) {
                IX_LOG_ERROR("RhiSandbox", "Swapchain resize failed.");
                return 1;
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
            IX_LOG_ERROR("RhiSandbox", "AcquireNextImage failed.");
            return 1;
        }

        if (enableDepth) {
            IRhiCommandList* cmd = device->BeginCommandList();
            if (cmd == nullptr) {
                IX_LOG_ERROR("RhiSandbox", "BeginCommandList failed.");
                return 1;
            }

            RhiRenderPassBeginDesc rp{};
            rp.swapchain           = swapchain.get();
            rp.swapchainImageIndex = imageIndex;
            rp.colorLoadOp         = RhiLoadOp::Clear;
            rp.colorStoreOp        = RhiStoreOp::Store;
            rp.clearColor          = RhiClearColor{0.08f, 0.12f, 0.18f, 1.0f};
            rp.depth.enableDepth   = true;
            rp.depth.depthLoadOp   = RhiLoadOp::Clear;
            rp.depth.depthStoreOp  = RhiStoreOp::DontCare;
            rp.depth.clearDepth    = 1.0f;

            cmd->BeginRenderPass(rp);
            cmd->EndRenderPass();
            if (!cmd->End() || !device->SubmitCommandList(cmd, swapchain.get(), imageIndex)) {
                IX_LOG_ERROR("RhiSandbox", "Failed to submit depth render pass command list.");
                return 1;
            }
        }

        const RhiResult presentRes = swapchain->Present(imageIndex);
        if (presentRes == RhiResult::OutOfDate || presentRes == RhiResult::Suboptimal ||
            acquireRes == RhiResult::Suboptimal) {
            needsResize = true;
        } else if (presentRes == RhiResult::Error) {
            IX_LOG_ERROR("RhiSandbox", "Present failed.");
            return 1;
        }

        ++presentedFrames;
        if (headless && presentedFrames >= 5) {
            window->RequestClose();
        }
    }

    device->WaitIdle();
    swapchain.reset();
    const RhiResourceStats finalStats = device->GetResourceStats();
    IX_LOG_INFO("RhiSandbox",
                "Closed cleanly after %llu presented frames (backend=%s, liveLeaks=%s, gpuBytes=%zu).",
                static_cast<unsigned long long>(presentedFrames),
                ToString(device->GetBackend()),
                finalStats.HasLeaks() ? "YES" : "NO",
                finalStats.allocatedGpuBytes);
    return 0;
}