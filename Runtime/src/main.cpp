#include "ixion/core/Capabilities.h"
#include "ixion/core/LinearAllocator.h"
#include "ixion/core/Log.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/engine/Scene.h"
#include "ixion/modulehost/ModuleHost.h"
#include "ixion/platform/Window.h"
#include "SampleModule.h"

#include <chrono>
#include <cstdlib>
#include <cstring>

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

    // 1. Capabilities & Tier Policy (ADR-004): config file first, CLI overrides file
    const HardwareCapabilities hw = ProbeHardwareCapabilities();
    TierConfigOverride tierOverride{};
    if (runtimeArgs.configPath != nullptr) {
        if (!LoadTierOverrideFromFile(runtimeArgs.configPath, tierOverride)) {
            IX_LOG_WARN("Runtime", "Could not load config file '%s'; continuing with defaults/CLI.",
                        runtimeArgs.configPath);
        }
    }
    (void)ParseTierOverrideFromArgs(argc, argv, tierOverride);

    const TierPolicy tierPolicy = ResolveTierPolicy(hw, tierOverride);
    LogCapabilitiesSummary(hw, tierPolicy);

    // 2. MemoryBudget & Frame Scratch Allocator
    MemoryBudget memoryBudget{};
    ApplyTierPolicyToMemoryBudget(tierPolicy, memoryBudget);

    LinearAllocator frameAllocator(Kilobytes(256), &memoryBudget);
    if (!frameAllocator.IsValid()) {
        IX_LOG_ERROR("Runtime", "Failed to allocate 256 KB frame scratch arena under active MemoryBudget.");
        return 1;
    }

    // 3. Platform Layer (WSI/HAL)
    const PlatformInfo platformInfo = DetectPlatformInfo(runtimeArgs.headless);
    IX_LOG_INFO("Runtime", "Platform: OS=%s | Detected WSI=%s | Active WSI=%s",
                ToString(platformInfo.os),
                ToString(platformInfo.detectedWsi),
                ToString(platformInfo.activeWsi));

    WindowDesc windowDesc{};
    windowDesc.title     = "Ixion Engine Runtime (ESC to exit)";
    windowDesc.width     = 1280;
    windowDesc.height    = 720;
    windowDesc.resizable = true;
    windowDesc.headless  = runtimeArgs.headless || !platformInfo.hasDisplay;

    auto window = CreatePlatformWindow(windowDesc);
    if (!window) {
        IX_LOG_ERROR("Runtime", "Failed to initialize platform window.");
        return 1;
    }

    // 4. Engine State & Context (Persistent owner — ADR-013)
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

    // 5. ModuleHost v0
    ModuleHost moduleHost{};
    if (!moduleHost.LoadAndInit(samples::GetSampleModuleDescriptor(), ctx)) {
        IX_LOG_ERROR("Runtime", "Failed to load user module.");
        return 1;
    }

    // 6. Main loop with decoupled fixed_update (60 Hz)
    constexpr f64 kFixedDt = 1.0 / 60.0;
    f64 accumulator        = 0.0;
    auto prevTime          = std::chrono::steady_clock::now();
    u64 drainedTelemetry   = 0;

    while (window->IsOpen() && !ctx.requestExit) {
        frameAllocator.Reset();
        window->PollEvents(input);

        f64 dt = kFixedDt;
        if (!windowDesc.headless) {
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

    // 7. Reverse-order shutdown
    moduleHost.ShutdownAndUnload(ctx);
    window.reset();

    IX_LOG_INFO("Runtime", "Ixion Runtime exited cleanly.");
    return 0;
}