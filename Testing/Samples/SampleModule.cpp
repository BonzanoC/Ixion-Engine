#include "SampleModule.h"
#include "ixion/core/Log.h"

#include <cstring>

namespace ixion::samples {
namespace {

constexpr const char* kChassisName = "CAT797F_Chassis";
constexpr const char* kCabinName   = "CAT797F_Cabin";
constexpr u32         kCanChannel  = 0x18FEF100U;

struct SimulationProgressComponent {
    u32 fixedStepsExecuted = 0;
    f32 speedMetersPerSec  = 6.0f;
};

Entity FindEntityByTag(Scene& scene, const char* targetName) noexcept {
    auto& registry = scene.GetRegistry();
    auto view      = registry.view<TagComponent>();
    for (const Entity entity : view) {
        if (std::strcmp(view.get<TagComponent>(entity).name, targetName) == 0) {
            return entity;
        }
    }
    return kNullEntity;
}

class SampleModule final : public IUserModule {
public:
    const char* GetName() const noexcept override {
        return "IxionSampleModule";
    }

    bool OnInit(EngineContext& ctx) noexcept override {
        IX_LOG_INFO("SampleModule", "OnInit — Active tier: %s | WSI: %s",
                    ToString(ctx.tierPolicy->tier),
                    ToString(ctx.platform->activeWsi));

        Entity chassis = FindEntityByTag(*ctx.scene, kChassisName);
        if (chassis == kNullEntity) {
            chassis = ctx.scene->CreateEntity(kChassisName);
            const Entity cabin = ctx.scene->CreateEntity(kCabinName);
            ctx.scene->SetParent(cabin, chassis);

            auto& registry = ctx.scene->GetRegistry();
            registry.get<TransformComponent>(chassis).local.position = Vec3{0.0f, 0.0f, 0.0f};
            registry.get<TransformComponent>(cabin).local.position   = Vec3{0.0f, 4.2f, 0.5f};
            registry.emplace<SimulationProgressComponent>(chassis);

            ctx.scene->MarkTransformDirty(chassis);
            ctx.scene->UpdateWorldTransforms();

            IX_LOG_INFO("SampleModule", "Created persistent scene hierarchy (%zu entities).",
                        ctx.scene->GetEntityCount());
        } else {
            IX_LOG_INFO("SampleModule", "Reattached to existing persistent scene state (%zu entities).",
                        ctx.scene->GetEntityCount());
        }

        return true;
    }

    void OnFixedUpdate(EngineContext& ctx, f64 fixedDt) noexcept override {
        const Entity chassis = FindEntityByTag(*ctx.scene, kChassisName);
        if (chassis == kNullEntity) {
            return;
        }

        auto& registry = ctx.scene->GetRegistry();
        auto& tr       = registry.get<TransformComponent>(chassis);
        auto& progress = registry.get<SimulationProgressComponent>(chassis);

        tr.local.position.x += progress.speedMetersPerSec * static_cast<f32>(fixedDt);
        ++progress.fixedStepsExecuted;

        ctx.scene->MarkTransformDirty(chassis);
        ctx.scene->UpdateWorldTransforms();

        // Exercise per-frame scratch allocator (reset by Runtime every frame)
        void* scratch = ctx.frameAllocator->Allocate(64, 16);
        if (scratch != nullptr) {
            std::memset(scratch, 0, 64);
        }

        TelemetrySample sample{};
        sample.channelId = kCanChannel;
        sample.sequence  = progress.fixedStepsExecuted;
        sample.valueA    = 750.0f + static_cast<f32>(progress.fixedStepsExecuted) * 15.0f; // simulated RPM
        sample.valueB    = tr.local.position.x;
        (void)ctx.telemetryQueue->TryPush(sample);
    }

    void OnUpdate(EngineContext& ctx, f64 dt) noexcept override {
        (void)dt;
        if (ctx.input->IsKeyPressed(KeyCode::Escape)) {
            IX_LOG_INFO("SampleModule", "ESC detected via EngineContext::input — requesting exit.");
            ctx.requestExit = true;
        }
    }

    void OnShutdown(EngineContext& ctx) noexcept override {
        // ADR-013: Do NOT wipe persistent engine scene entities on module unload.
        IX_LOG_INFO("SampleModule", "OnShutdown — leaving %zu persistent entities intact in Engine.",
                    ctx.scene->GetEntityCount());
    }
};

} // namespace

ModuleDescriptor GetSampleModuleDescriptor() noexcept {
    return MakeStaticModuleDescriptor<SampleModule>("IxionSampleModule");
}

} // namespace ixion::samples