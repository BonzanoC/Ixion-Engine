#include "ixion/core/Capabilities.h"
#include "ixion/core/LinearAllocator.h"
#include "ixion/core/Log.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/engine/Scene.h"
#include "ixion/modulehost/ModuleHost.h"
#include "ixion/platform/Window.h"
#include "ixion/rhi/IRhiDevice.h"
#include "SampleModule.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace ixion;

namespace {

struct RuntimeArgs {
    bool        headless   = false;
    u64         maxFrames  = 0; // 0 = unlimited
    const char* configPath = nullptr;
};

RuntimeArgs ParseRuntimeArgs(int argc, char** argv) noexcept {
    RuntimeArgs args{};
    constexpr const char* kMaxFramesPrefix = "--max-frames=";
    constexpr const char* kConfigPrefix    = "--config=";
    const usize maxFramesLen               = std::strlen(kMaxFramesPrefix);
    const usize configLen                  = std::strlen(kConfigPrefix);

    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        if (std::strcmp(argv[i], "--headless") == 0) {
            args.headless = true;
        } else if (std::strncmp(argv[i], kMaxFramesPrefix, maxFramesLen) == 0) {
            char* endPtr = nullptr;
            const unsigned long long parsed = std::strtoull(argv[i] + maxFramesLen, &endPtr, 10);
            if (endPtr != (argv[i] + maxFramesLen) && *endPtr == '\0') {
                args.maxFrames = static_cast<u64>(parsed);
            }
        } else if (std::strncmp(argv[i], kConfigPrefix, configLen) == 0) {
            args.configPath = argv[i] + configLen;
        }
    }

    return args;
}

} // namespace

int main(int argc, char** argv) {
    const RuntimeArgs runtimeArgs = ParseRuntimeArgs(argc, argv);

    IX_LOG_INFO("Runtime", "Ixion Runtime starting...");

    // 1. Platform & Hardware probe
    const PlatformInfo platformInfo = DetectPlatformInfo(runtimeArgs.headless);
    HardwareCapabilities hw         = ProbeHardwareCapabilities();

    TierConfigOverride tierOverride{};
    if (runtimeArgs.configPath != nullptr) {
        if (!LoadTierOverrideFromFile(runtimeArgs.configPath, tierOverride)) {
            IX_LOG_WARN("Runtime", "Could not load config file '%s'; continuing with defaults/CLI.",
                        runtimeArgs.configPath);
        }
    }
    (void)ParseTierOverrideFromArgs(argc, argv, tierOverride);

    const bool useHeadless = runtimeArgs.headless || !platformInfo.hasDisplay;

    // 2. RHI Device (Null in headless/ARM64 Level-1; Vulkan on desktop display)
    RhiDeviceDesc rhiDesc{};
    rhiDesc.preferredBackend  = useHeadless ? RhiBackend::Null : RhiBackend::Vulkan;
    rhiDesc.appName           = "Ixion Engine Runtime";
#if defined(NDEBUG)
    rhiDesc.enableValidation  = false;
#else
    rhiDesc.enableValidation  = true;
#endif
    rhiDesc.preferDiscreteGpu = true;

    auto rhiDevice = CreateRhiDevice(rhiDesc);
    if (!rhiDevice) {
        IX_LOG_ERROR("Runtime", "Failed to initialize RHI device.");
        return 1;
    }

    // Feed GPU capabilities into Core/Capabilities before resolving TierPolicy (ADR-004)
    hw.gpu = rhiDevice->GetGpuCapabilities();
    const TierPolicy tierPolicy = ResolveTierPolicy(hw, tierOverride);
    LogCapabilitiesSummary(hw, tierPolicy);

    // 3. MemoryBudget & Frame Scratch Allocator
    MemoryBudget memoryBudget{};
    ApplyTierPolicyToMemoryBudget(tierPolicy, memoryBudget);

    LinearAllocator frameAllocator(Kilobytes(256), &memoryBudget);
    if (!frameAllocator.IsValid()) {
        IX_LOG_ERROR("Runtime", "Failed to allocate 256 KB frame scratch arena under active MemoryBudget.");
        return 1;
    }

    // 4. Platform Window & Optional Swapchain
    IX_LOG_INFO("Runtime", "Platform: OS=%s | Detected WSI=%s | Active WSI=%s",
                ToString(platformInfo.os),
                ToString(platformInfo.detectedWsi),
                ToString(platformInfo.activeWsi));

    WindowDesc windowDesc{};
    windowDesc.title     = "Ixion Engine Runtime (ESC to exit)";
    windowDesc.width     = 1280;
    windowDesc.height    = 720;
    windowDesc.resizable = true;
    windowDesc.headless  = useHeadless;

    auto window = CreatePlatformWindow(windowDesc);
    if (!window) {
        IX_LOG_ERROR("Runtime", "Failed to initialize platform window.");
        return 1;
    }

    std::unique_ptr<IRhiSwapchain> swapchain{};
    if (!useHeadless) {
        RhiSwapchainDesc scDesc{};
        scDesc.windowHandle    = window->GetNativeHandle();
        scDesc.width           = window->GetWidth();
        scDesc.height          = window->GetHeight();
        scDesc.presentMode     = RhiPresentMode::Fifo;
        scDesc.preferredFormat = RhiFormat::BGRA8_SRGB;

        swapchain = rhiDevice->CreateSwapchain(scDesc);
        if (!swapchain) {
            IX_LOG_ERROR("Runtime", "Failed to initialize RHI swapchain.");
            return 1;
        }
    }

    // 5. Engine State & Context (Persistent owner - ADR-013)
    Scene          scene{};
    InputState     input{};
    TelemetryQueue telemetryQueue{};

    EngineContext ctx{};
    ctx.scene          = &scene;
    ctx.hardware       = &hw;
    ctx.tierPolicy     = &tierPolicy;
    ctx.platform       = &platformInfo;
    ctx.memoryBudget   = &memoryBudget;
    ctx.frameAllocator = &frameAllocator;
    ctx.input          = &input;
    ctx.telemetryQueue = &telemetryQueue;
    ctx.rhiDevice      = rhiDevice.get();

    // 6. ModuleHost v0
    ModuleHost moduleHost{};
    if (!moduleHost.LoadAndInit(samples::GetSampleModuleDescriptor(), ctx)) {
        IX_LOG_ERROR("Runtime", "Failed to load user module.");
        return 1;
    }

    // 7. Main loop with decoupled fixed_update (60 Hz)
    constexpr f64 kFixedDt = 1.0 / 60.0;
    f64 accumulator        = 0.0;
    auto prevTime          = std::chrono::steady_clock::now();
    u64 drainedTelemetry   = 0;
    bool needsResize       = false;

    while (window->IsOpen() && !ctx.requestExit) {
        frameAllocator.Reset();
        window->PollEvents(input);

        f64 dt = kFixedDt;
        if (!useHeadless) {
            const auto now = std::chrono::steady_clock::now();
            dt             = std::chrono::duration<f64>(now - prevTime).count();
            prevTime       = now;
            if (dt > 0.1) {
                dt = 0.1;
            }
        }

        accumulator += dt;
        while (accumulator >= kFixedDt) {
            moduleHost.StepFixedUpdate(ctx, kFixedDt);
            accumulator -= kFixedDt;
        }

        moduleHost.StepUpdate(ctx, dt);

        // Drain lock-free telemetry queue on the engine side
        TelemetrySample sample{};
        while (telemetryQueue.TryPop(sample)) {
            ++drainedTelemetry;
        }

        // Render frame through agnostic RHI when presenting to a display
        if (swapchain != nullptr && !ctx.requestExit) {
            if (window->ConsumeResizedFlag()) {
                needsResize = true;
            }

            if (window->IsMinimized() || window->GetWidth() == 0 || window->GetHeight() == 0) {
                (void)swapchain->Resize(0, 0);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            } else {
                if (needsResize) {
                    const RhiResult r = swapchain->Resize(window->GetWidth(), window->GetHeight());
                    if (r == RhiResult::Success) {
                        needsResize = false;
                    }
                }

                if (!needsResize) {
                    u32 imageIndex = 0;
                    const RhiResult acq = swapchain->AcquireNextImage(imageIndex);
                    if (acq == RhiResult::OutOfDate) {
                        needsResize = true;
                    } else if (acq == RhiResult::Success || acq == RhiResult::Suboptimal) {
                        IRhiCommandList* cmd = rhiDevice->BeginCommandList();
                        if (cmd != nullptr) {
                            RhiRenderPassBeginDesc rp{};
                            rp.swapchain           = swapchain.get();
                            rp.swapchainImageIndex = imageIndex;
                            rp.colorLoadOp         = RhiLoadOp::Clear;
                            rp.colorStoreOp        = RhiStoreOp::Store;
                            rp.clearColor          = RhiClearColor{0.07f, 0.09f, 0.12f, 1.0f};
                            cmd->BeginRenderPass(rp);
                            cmd->EndRenderPass();
                            if (cmd->End()) {
                                (void)rhiDevice->SubmitCommandList(cmd, swapchain.get(), imageIndex);
                            }
                        }

                        const RhiResult pres = swapchain->Present(imageIndex);
                        if (pres == RhiResult::OutOfDate || pres == RhiResult::Suboptimal ||
                            acq == RhiResult::Suboptimal) {
                            needsResize = true;
                        }
                    }
                }
            }
        }

        ctx.totalTimeSeconds += dt;
        ++ctx.frameIndex;

        if (runtimeArgs.maxFrames > 0 && ctx.frameIndex >= runtimeArgs.maxFrames) {
            ctx.requestExit = true;
        }
    }

    const MemoryBudgetStats memStats = memoryBudget.GetStats();
    IX_LOG_INFO("Runtime", "Shutting down after %llu frames | entities=%zu | telemetrySamples=%llu | memPeak=%zu bytes",
                static_cast<unsigned long long>(ctx.frameIndex),
                scene.GetEntityCount(),
                static_cast<unsigned long long>(drainedTelemetry),
                memStats.peakBytes);

    // 8. Reverse-order shutdown (GPU idle -> Module -> Swapchain -> Device -> Window)
    rhiDevice->WaitIdle();
    moduleHost.ShutdownAndUnload(ctx);
    swapchain.reset();
    rhiDevice.reset();
    window.reset();

    IX_LOG_INFO("Runtime", "Ixion Runtime exited cleanly.");
    return 0;
}