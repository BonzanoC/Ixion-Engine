#pragma once

#include "ixion/core/Allocator.h"
#include "ixion/core/Capabilities.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/core/SpscRingBuffer.h"
#include "ixion/core/Types.h"
#include "ixion/engine/Scene.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/PlatformTypes.h"
#include "ixion/rhi/IRhiDevice.h"

namespace ixion {

struct TelemetrySample {
    u32 channelId = 0;
    u32 sequence  = 0;
    f32 valueA    = 0.0f;
    f32 valueB    = 0.0f;
};

using TelemetryQueue = SpscRingBuffer<TelemetrySample, 256>;

// Persistent engine-owned boundary exposed to user modules (ADR-013).
// User modules must store persistent simulation state here (e.g., in Scene),
// never inside module globals or persistent class members.
struct EngineContext {
    IRhiDevice* rhiDevice = nullptr;
    Scene*                      scene            = nullptr;
    const HardwareCapabilities* hardware         = nullptr;
    const TierPolicy*           tierPolicy       = nullptr;
    const PlatformInfo*         platform         = nullptr;
    MemoryBudget*               memoryBudget     = nullptr;
    IAllocator*                 frameAllocator   = nullptr;
    const InputState*           input            = nullptr;
    TelemetryQueue*             telemetryQueue   = nullptr;

    u64                         frameIndex       = 0;
    f64                         totalTimeSeconds = 0.0;
    bool                        requestExit      = false;

    bool IsValid() const noexcept {
        return scene != nullptr &&
               rhiDevice != nullptr &&
               hardware != nullptr &&
               tierPolicy != nullptr &&
               platform != nullptr &&
               memoryBudget != nullptr &&
               frameAllocator != nullptr &&
               input != nullptr &&
               telemetryQueue != nullptr;
    }
};

} // namespace ixion