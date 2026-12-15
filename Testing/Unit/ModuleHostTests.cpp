#include "ixion/core/Capabilities.h"
#include "ixion/core/LinearAllocator.h"
#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/engine/Scene.h"
#include "ixion/modulehost/ModuleHost.h"
#include "ixion/platform/Input.h"
#include "ixion/platform/PlatformTypes.h"
#include "SampleModule.h"
#include "ixion/rhi/IRhiDevice.h"

#include <cstdio>
#include <cstring>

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

f32 GetChassisWorldX(const Scene& scene) noexcept {
    const auto& registry = scene.GetRegistry();
    auto view            = registry.view<const TagComponent, const TransformComponent>();
    for (const Entity entity : view) {
        if (std::strcmp(view.get<const TagComponent>(entity).name, "CAT797F_Chassis") == 0) {
            const Mat4& world = view.get<const TransformComponent>(entity).worldMatrix;
            return world[3][0];
        }
    }
    return -1.0f;
}

void TestModuleApiMismatchAndLifecycle() {
    const HardwareCapabilities hw       = ProbeHardwareCapabilities();
    const TierPolicy           policy   = BuildTierPolicy(TierLevel::Tier1, hw);
    const PlatformInfo         platform = DetectPlatformInfo(true);

    RhiDeviceDesc rhiDesc{};
    rhiDesc.preferredBackend = RhiBackend::Null;
    auto rhiDevice           = CreateRhiDevice(rhiDesc);
    IX_TEST_CHECK(rhiDevice != nullptr);

    MemoryBudget    budget{};
    ApplyTierPolicyToMemoryBudget(policy, budget);
    LinearAllocator frameArena(Kilobytes(64), &budget);
    Scene           scene{};
    InputState      input{};
    TelemetryQueue  telemetry{};

    EngineContext ctx{};
    ctx.scene          = &scene;
    ctx.hardware       = &hw;
    ctx.tierPolicy     = &policy;
    ctx.platform       = &platform;
    ctx.memoryBudget   = &budget;
    ctx.frameAllocator = &frameArena;
    ctx.input          = &input;
    ctx.telemetryQueue = &telemetry;
    ctx.rhiDevice = rhiDevice.get();

    ModuleHost host{};

    // 1. Reject incompatible API version
    ModuleDescriptor badDesc = samples::GetSampleModuleDescriptor();
    badDesc.apiVersion       = kModuleApiVersion + 99;
    IX_TEST_CHECK(!host.LoadAndInit(badDesc, ctx));
    IX_TEST_CHECK(!host.IsLoaded());
    IX_TEST_CHECK(scene.GetEntityCount() == 0);

    // 2. Load valid module and execute 3 fixed steps
    const ModuleDescriptor goodDesc = samples::GetSampleModuleDescriptor();
    IX_TEST_CHECK(host.LoadAndInit(goodDesc, ctx));
    IX_TEST_CHECK(host.IsLoaded());
    IX_TEST_CHECK(scene.GetEntityCount() == 2);

    constexpr f64 kDt = 1.0 / 60.0;
    for (int i = 0; i < 3; ++i) {
        frameArena.Reset();
        host.StepFixedUpdate(ctx, kDt);
        host.StepUpdate(ctx, kDt);
    }

    const f32 xAfterFirstRun = GetChassisWorldX(scene);
    IX_TEST_CHECK(math::ApproxEqual(xAfterFirstRun, 0.3f, 1e-4f)); // 6 m/s * (3/60)s = 0.3 m
    IX_TEST_CHECK(telemetry.SizeApprox() == 3);

    // 3. ADR-013 Boundary Proof: unload module -> engine state persists -> reload fresh module instance
    host.ShutdownAndUnload(ctx);
    IX_TEST_CHECK(!host.IsLoaded());
    IX_TEST_CHECK(scene.GetEntityCount() == 2);
    IX_TEST_CHECK(math::ApproxEqual(GetChassisWorldX(scene), xAfterFirstRun, 1e-4f));

    IX_TEST_CHECK(host.LoadAndInit(goodDesc, ctx));
    IX_TEST_CHECK(scene.GetEntityCount() == 2); // Reattached cleanly without duplicating entities

    for (int i = 0; i < 2; ++i) {
        frameArena.Reset();
        host.StepFixedUpdate(ctx, kDt);
    }

    const f32 xAfterReload = GetChassisWorldX(scene);
    IX_TEST_CHECK(math::ApproxEqual(xAfterReload, 0.5f, 1e-4f)); // 0.3 m + 6 m/s * (2/60)s = 0.5 m
    IX_TEST_CHECK(telemetry.SizeApprox() == 5);

    TelemetrySample sample{};
    u32 lastSeq = 0;
    while (telemetry.TryPop(sample)) {
        IX_TEST_CHECK(sample.sequence == lastSeq + 1);
        lastSeq = sample.sequence;
    }
    IX_TEST_CHECK(lastSeq == 5);

    host.ShutdownAndUnload(ctx);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion ModuleHost & ADR-013 Boundary test suite...");

    TestModuleApiMismatchAndLifecycle();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL MODULEHOST TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "MODULEHOST TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}