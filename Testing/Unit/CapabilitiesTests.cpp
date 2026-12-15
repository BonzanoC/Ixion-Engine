#include "ixion/core/Capabilities.h"
#include "ixion/core/LinearAllocator.h"
#include "ixion/core/Log.h"

#include <cstdio>
#include <fstream>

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

void TestHardwareProbeAndAutoTier() {
    const HardwareCapabilities hw = ProbeHardwareCapabilities();
    IX_TEST_CHECK(hw.cpuArch != CpuArch::Unknown);
    IX_TEST_CHECK(hw.cpuLogicalCores >= 1);
    IX_TEST_CHECK(hw.totalRamBytes > 0);

    HardwareCapabilities v710{};
    v710.cpuArch            = CpuArch::ARM64;
    v710.totalRamBytes      = 1024ULL * 1024ULL * 1024ULL;
    v710.gpu.probed         = true;
    v710.gpu.supportsVulkan = false;
    IX_TEST_CHECK(ResolveTierAuto(v710) == TierLevel::Tier0);

    HardwareCapabilities jetson{};
    jetson.cpuArch                 = CpuArch::ARM64;
    jetson.totalRamBytes           = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    jetson.gpu.probed              = true;
    jetson.gpu.supportsVulkan      = true;
    jetson.gpu.isTbdr              = true;
    jetson.gpu.supportsMeshShaders = true;
    IX_TEST_CHECK(ResolveTierAuto(jetson) == TierLevel::Tier1);

    const TierPolicy jetsonPolicy = BuildTierPolicy(TierLevel::Tier1, jetson);
    IX_TEST_CHECK(jetsonPolicy.renderBackend == RenderBackendType::Vulkan);
    IX_TEST_CHECK(jetsonPolicy.allowMeshShaders);
}

void TestCliAndConfigOverrides() {
    const HardwareCapabilities hw = ProbeHardwareCapabilities();

    char arg0[] = "IxionTest";
    char arg1[] = "--tier=0";
    char* argv0[] = {arg0, arg1};

    TierConfigOverride override0{};
    IX_TEST_CHECK(ParseTierOverrideFromArgs(2, argv0, override0));
    IX_TEST_CHECK(override0.hasTierOverride && override0.forcedTier == TierLevel::Tier0);

    const TierPolicy p0 = ResolveTierPolicy(hw, override0);
    IX_TEST_CHECK(p0.tier == TierLevel::Tier0);
    IX_TEST_CHECK(p0.renderBackend == RenderBackendType::GLES31);
    IX_TEST_CHECK(p0.strictMemoryCap);
    IX_TEST_CHECK(!p0.allowMeshShaders);

    MemoryBudget budget{};
    ApplyTierPolicyToMemoryBudget(p0, budget);
    const MemoryBudgetStats stats = budget.GetStats();
    IX_TEST_CHECK(stats.strictMode);
    IX_TEST_CHECK(stats.limitBytes == p0.cpuMemoryBudgetBytes);

    const char* cfgPath = "ixion_test_tier.cfg";
    {
        std::ofstream out(cfgPath);
        out << "# Ixion test config\n";
        out << "tier = 1\n";
        out << "cpu_budget_mb = 32\n";
    }

    TierConfigOverride fileOverride{};
    IX_TEST_CHECK(LoadTierOverrideFromFile(cfgPath, fileOverride));
    IX_TEST_CHECK(fileOverride.hasTierOverride && fileOverride.forcedTier == TierLevel::Tier1);
    IX_TEST_CHECK(fileOverride.hasCpuBudgetOverride && fileOverride.forcedCpuBudgetBytes == Megabytes(32));

    const TierPolicy pFile = ResolveTierPolicy(hw, fileOverride);
    IX_TEST_CHECK(pFile.tier == TierLevel::Tier1);
    IX_TEST_CHECK(pFile.cpuMemoryBudgetBytes == Megabytes(32));
    LogCapabilitiesSummary(hw, pFile);

    std::remove(cfgPath);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Capabilities & Tier Policy test suite...");

    TestHardwareProbeAndAutoTier();
    TestCliAndConfigOverrides();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL CAPABILITIES TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "CAPABILITIES TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}