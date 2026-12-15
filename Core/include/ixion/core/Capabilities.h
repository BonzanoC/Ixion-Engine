#pragma once

#include "ixion/core/MemoryBudget.h"
#include "ixion/core/Types.h"

namespace ixion {

enum class CpuArch : u8 {
    Unknown = 0,
    X86_64,
    ARM64
};

enum class TierLevel : u8 {
    Tier0 = 0, // HMI / 2.5D constrained embedded (e.g., V710, GLES 3.1)
    Tier1 = 1, // Embedded / Industrial full Vulkan (e.g., Jetson Orin, X1200)
    Tier2 = 2  // Development workstation (discrete RTX-class GPU)
};

enum class RenderBackendType : u8 {
    None = 0,
    GLES31,
    Vulkan
};

struct GpuCapabilities {
    bool probed                    = false;
    bool supportsVulkan            = false;
    bool supportsBufferDeviceAddr  = false;
    bool supportsDrawIndirectCount = false;
    bool supportsMeshShaders       = false;
    bool isTbdr                    = false;
    bool isUma                     = false;
    u64  vramBytes                 = 0;
};

struct HardwareCapabilities {
    CpuArch         cpuArch           = CpuArch::Unknown;
    u32             cpuLogicalCores   = 0;
    u64             totalRamBytes     = 0;
    u64             availableRamBytes = 0;
    GpuCapabilities gpu{};
};

struct TierPolicy {
    TierLevel         tier                 = TierLevel::Tier1;
    RenderBackendType renderBackend        = RenderBackendType::Vulkan;
    usize             cpuMemoryBudgetBytes = 0;
    usize             gpuMemoryBudgetBytes = 0;
    bool              strictMemoryCap      = true;
    bool              allowMeshShaders     = false;
    bool              enableShadows        = true;
    u32               maxLightsPerCluster  = 64;
};

struct TierConfigOverride {
    bool      hasTierOverride      = false;
    TierLevel forcedTier           = TierLevel::Tier1;
    bool      hasCpuBudgetOverride = false;
    usize     forcedCpuBudgetBytes = 0;
};

const char* ToString(CpuArch arch) noexcept;
const char* ToString(TierLevel tier) noexcept;
const char* ToString(RenderBackendType backend) noexcept;

HardwareCapabilities ProbeHardwareCapabilities() noexcept;
TierLevel            ResolveTierAuto(const HardwareCapabilities& hw) noexcept;
TierPolicy           BuildTierPolicy(TierLevel tier, const HardwareCapabilities& hw) noexcept;
TierPolicy           ResolveTierPolicy(const HardwareCapabilities& hw,
                                       const TierConfigOverride& overrideCfg) noexcept;

bool ParseTierOverrideFromArgs(int argc, char** argv, TierConfigOverride& outOverride) noexcept;
bool LoadTierOverrideFromFile(const char* filePath, TierConfigOverride& outOverride) noexcept;

void ApplyTierPolicyToMemoryBudget(const TierPolicy& policy, MemoryBudget& budget) noexcept;
void LogCapabilitiesSummary(const HardwareCapabilities& hw, const TierPolicy& policy) noexcept;

} // namespace ixion