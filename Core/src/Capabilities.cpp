#include "ixion/core/Capabilities.h"
#include "ixion/core/Log.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#elif defined(__linux__)
    #include <unistd.h>
#endif

namespace ixion {
namespace {

constexpr u64 GigabytesU64(u64 gb) noexcept {
    return gb * 1024ULL * 1024ULL * 1024ULL;
}

std::string TrimWhitespace(const std::string& input) {
    usize start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start])) != 0) {
        ++start;
    }
    usize end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
        --end;
    }
    return input.substr(start, end - start);
}

bool ParseTierNumber(const char* str, TierLevel& outTier) noexcept {
    if (str == nullptr || str[0] == '\0' || str[1] != '\0') {
        return false;
    }
    switch (str[0]) {
        case '0': outTier = TierLevel::Tier0; return true;
        case '1': outTier = TierLevel::Tier1; return true;
        case '2': outTier = TierLevel::Tier2; return true;
        default:  return false;
    }
}

} // namespace

const char* ToString(CpuArch arch) noexcept {
    switch (arch) {
        case CpuArch::X86_64:  return "x86_64";
        case CpuArch::ARM64:   return "aarch64";
        case CpuArch::Unknown: return "Unknown";
    }
    return "Unknown";
}

const char* ToString(TierLevel tier) noexcept {
    switch (tier) {
        case TierLevel::Tier0: return "Tier0 (HMI/Constrained)";
        case TierLevel::Tier1: return "Tier1 (Embedded/Industrial Vulkan)";
        case TierLevel::Tier2: return "Tier2 (Workstation)";
    }
    return "Unknown";
}

const char* ToString(RenderBackendType backend) noexcept {
    switch (backend) {
        case RenderBackendType::None:   return "None";
        case RenderBackendType::GLES31: return "GLES 3.1";
        case RenderBackendType::Vulkan: return "Vulkan 1.2/1.3";
    }
    return "Unknown";
}

HardwareCapabilities ProbeHardwareCapabilities() noexcept {
    HardwareCapabilities hw{};

#if defined(__aarch64__) || defined(_M_ARM64)
    hw.cpuArch = CpuArch::ARM64;
#elif defined(__x86_64__) || defined(_M_X64)
    hw.cpuArch = CpuArch::X86_64;
#else
    hw.cpuArch = CpuArch::Unknown;
#endif

    hw.cpuLogicalCores = std::thread::hardware_concurrency();
    if (hw.cpuLogicalCores == 0) {
        hw.cpuLogicalCores = 1;
    }

#if defined(_WIN32)
    MEMORYSTATUSEX memStatus{};
    memStatus.dwLength = sizeof(memStatus);
    if (GlobalMemoryStatusEx(&memStatus) != 0) {
        hw.totalRamBytes     = static_cast<u64>(memStatus.ullTotalPhys);
        hw.availableRamBytes = static_cast<u64>(memStatus.ullAvailPhys);
    }
#elif defined(__linux__)
    const long pageSize  = sysconf(_SC_PAGE_SIZE);
    const long physPages = sysconf(_SC_PHYS_PAGES);
    if (pageSize > 0 && physPages > 0) {
        hw.totalRamBytes = static_cast<u64>(pageSize) * static_cast<u64>(physPages);
    }
    #if defined(_SC_AVPHYS_PAGES)
    const long availPages = sysconf(_SC_AVPHYS_PAGES);
    if (pageSize > 0 && availPages > 0) {
        hw.availableRamBytes = static_cast<u64>(pageSize) * static_cast<u64>(availPages);
    }
    #endif
#endif

    return hw;
}

TierLevel ResolveTierAuto(const HardwareCapabilities& hw) noexcept {
    if (hw.gpu.probed) {
        if (!hw.gpu.supportsVulkan) {
            return TierLevel::Tier0;
        }
        if (!hw.gpu.isTbdr &&
            hw.totalRamBytes >= GigabytesU64(16) &&
            hw.gpu.vramBytes >= GigabytesU64(4)) {
            return TierLevel::Tier2;
        }
        return TierLevel::Tier1;
    }

    // Pre-RHI heuristic based on CPU arch and physical RAM
    if (hw.totalRamBytes > 0 && hw.totalRamBytes <= GigabytesU64(2)) {
        return TierLevel::Tier0;
    }
    if (hw.cpuArch == CpuArch::X86_64 && hw.totalRamBytes >= GigabytesU64(16)) {
        return TierLevel::Tier2;
    }
    return TierLevel::Tier1;
}

TierPolicy BuildTierPolicy(TierLevel tier, const HardwareCapabilities& hw) noexcept {
    TierPolicy policy{};
    policy.tier = tier;

    switch (tier) {
        case TierLevel::Tier0:
            policy.renderBackend        = RenderBackendType::GLES31;
            policy.cpuMemoryBudgetBytes = Megabytes(64);
            policy.gpuMemoryBudgetBytes = Megabytes(128);
            policy.strictMemoryCap      = true;
            policy.allowMeshShaders     = false;
            policy.enableShadows        = false;
            policy.maxLightsPerCluster  = 8;
            policy.clusterGridX         = 8;
            policy.clusterGridY         = 4;
            policy.clusterGridZ         = 8;
            policy.shadowMapResolution  = 0;
            policy.shadowCascadeCount   = 0;
            policy.enableDepthPrepass   = false;
            policy.enableHdr            = false;
            policy.enableBloom          = false;
            policy.maxTextureDimension  = 512U;
            policy.textureMipSkip       = 0U;
            break;

        case TierLevel::Tier1:
            policy.renderBackend        = RenderBackendType::Vulkan;
            policy.cpuMemoryBudgetBytes = Megabytes(512);
            policy.gpuMemoryBudgetBytes = Megabytes(1024);
            policy.strictMemoryCap      = true;
            policy.allowMeshShaders     = hw.gpu.probed && hw.gpu.supportsMeshShaders;
            policy.enableShadows        = true;
            policy.maxLightsPerCluster  = 64;
            policy.clusterGridX         = 12;
            policy.clusterGridY         = 8;
            policy.clusterGridZ         = 16;
            policy.shadowMapResolution  = 1024;
            policy.shadowCascadeCount   = 2;
            policy.enableDepthPrepass   = !(hw.gpu.probed && hw.gpu.isTbdr);
            policy.enableHdr            = true;
            policy.enableBloom          = true;
            policy.maxTextureDimension  = 1024U;
            policy.textureMipSkip       = 0U;
            break;

        case TierLevel::Tier2:
            policy.renderBackend        = RenderBackendType::Vulkan;
            policy.cpuMemoryBudgetBytes = Megabytes(2048);
            policy.gpuMemoryBudgetBytes = Megabytes(4096);
            policy.strictMemoryCap      = false;
            policy.allowMeshShaders     = !hw.gpu.probed || hw.gpu.supportsMeshShaders;
            policy.enableShadows        = true;
            policy.maxLightsPerCluster  = 128;
            policy.clusterGridX         = 16;
            policy.clusterGridY         = 9;
            policy.clusterGridZ         = 24;
            policy.shadowMapResolution  = 2048;
            policy.shadowCascadeCount   = 4;
            policy.enableDepthPrepass   = !(hw.gpu.probed && hw.gpu.isTbdr);
            policy.enableHdr            = true;
            policy.enableBloom          = true;
            policy.maxTextureDimension  = 4096U;
            policy.textureMipSkip       = 0U;
            break;
    }

    return policy;
}

TierPolicy ResolveTierPolicy(const HardwareCapabilities& hw,
                             const TierConfigOverride& overrideCfg) noexcept {
    const TierLevel selectedTier = overrideCfg.hasTierOverride
                                       ? overrideCfg.forcedTier
                                       : ResolveTierAuto(hw);

    TierPolicy policy = BuildTierPolicy(selectedTier, hw);
    if (overrideCfg.hasCpuBudgetOverride && overrideCfg.forcedCpuBudgetBytes > 0) {
        policy.cpuMemoryBudgetBytes = overrideCfg.forcedCpuBudgetBytes;
    }
    return policy;
}

bool ParseTierOverrideFromArgs(int argc, char** argv, TierConfigOverride& outOverride) noexcept {
    bool parsedAny = false;
    constexpr const char* kTierPrefix = "--tier=";
    const usize prefixLen = std::strlen(kTierPrefix);

    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        if (std::strncmp(argv[i], kTierPrefix, prefixLen) == 0) {
            TierLevel parsedTier = TierLevel::Tier1;
            if (ParseTierNumber(argv[i] + prefixLen, parsedTier)) {
                outOverride.hasTierOverride = true;
                outOverride.forcedTier      = parsedTier;
                parsedAny = true;
            }
        } else if (std::strcmp(argv[i], "--tier") == 0 && (i + 1) < argc) {
            TierLevel parsedTier = TierLevel::Tier1;
            if (ParseTierNumber(argv[i + 1], parsedTier)) {
                outOverride.hasTierOverride = true;
                outOverride.forcedTier      = parsedTier;
                parsedAny = true;
                ++i;
            }
        }
    }

    return parsedAny;
}

bool LoadTierOverrideFromFile(const char* filePath, TierConfigOverride& outOverride) noexcept {
    if (filePath == nullptr) {
        return false;
    }

    std::ifstream file(filePath);
    if (!file.is_open()) {
        return false;
    }

    bool parsedAny = false;
    std::string line;
    while (std::getline(file, line)) {
        const usize commentPos = line.find('#');
        if (commentPos != std::string::npos) {
            line.erase(commentPos);
        }

        const usize eqPos = line.find('=');
        if (eqPos == std::string::npos) {
            continue;
        }

        const std::string key   = TrimWhitespace(line.substr(0, eqPos));
        const std::string value = TrimWhitespace(line.substr(eqPos + 1));

        if (key == "tier") {
            TierLevel parsedTier = TierLevel::Tier1;
            if (ParseTierNumber(value.c_str(), parsedTier)) {
                outOverride.hasTierOverride = true;
                outOverride.forcedTier      = parsedTier;
                parsedAny = true;
            }
        } else if (key == "cpu_budget_mb") {
            char* endPtr = nullptr;
            const unsigned long mb = std::strtoul(value.c_str(), &endPtr, 10);
            if (endPtr != value.c_str() && *endPtr == '\0' && mb > 0) {
                outOverride.hasCpuBudgetOverride = true;
                outOverride.forcedCpuBudgetBytes = Megabytes(static_cast<usize>(mb));
                parsedAny = true;
            }
        }
    }

    return parsedAny;
}

void ApplyTierPolicyToMemoryBudget(const TierPolicy& policy, MemoryBudget& budget) noexcept {
    if (policy.tier == TierLevel::Tier0) {
        budget.ConfigureAsIfTier0(policy.cpuMemoryBudgetBytes);
    } else {
        budget.Configure(policy.cpuMemoryBudgetBytes, policy.strictMemoryCap);
    }
}

void LogCapabilitiesSummary(const HardwareCapabilities& hw, const TierPolicy& policy) noexcept {
    const u64 totalRamMB = hw.totalRamBytes / (1024ULL * 1024ULL);
    const u64 budgetMB   = static_cast<u64>(policy.cpuMemoryBudgetBytes) / (1024ULL * 1024ULL);

    IX_LOG_INFO("Capabilities", "HW: arch=%s | cores=%u | RAM=%llu MB | GPU probed=%s",
                ToString(hw.cpuArch),
                hw.cpuLogicalCores,
                static_cast<unsigned long long>(totalRamMB),
                hw.gpu.probed ? "yes" : "no");

    if (hw.gpu.probed) {
        const u64 vramMB = hw.gpu.vramBytes / (1024ULL * 1024ULL);
        IX_LOG_INFO("Capabilities",
                    "GPU: Vulkan=%s | VRAM=%llu MB | arch=%s | mem=%s | BDA=%s | IndirectCount=%s | MeshShaders=%s",
                    hw.gpu.supportsVulkan ? "yes" : "no",
                    static_cast<unsigned long long>(vramMB),
                    hw.gpu.isTbdr ? "TBDR" : "IMR",
                    hw.gpu.isUma ? "UMA" : "Discrete",
                    hw.gpu.supportsBufferDeviceAddr ? "yes" : "no",
                    hw.gpu.supportsDrawIndirectCount ? "yes" : "no",
                    hw.gpu.supportsMeshShaders ? "yes" : "no");
    }

    IX_LOG_INFO("Capabilities", "Policy: %s | backend=%s | cpuBudget=%llu MB (strict=%s) | meshShaders=%s",
                ToString(policy.tier),
                ToString(policy.renderBackend),
                static_cast<unsigned long long>(budgetMB),
                policy.strictMemoryCap ? "ON" : "OFF",
                policy.allowMeshShaders ? "allowed" : "disabled");
}

} // namespace ixion