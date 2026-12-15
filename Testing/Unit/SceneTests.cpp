#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Scene.h"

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

void TestHierarchyAndTransformPropagation() {
    Scene scene{};

    const Entity chassis = scene.CreateEntity("CAT797F_Chassis");
    const Entity cabin   = scene.CreateEntity("CAT797F_Cabin");
    const Entity seat    = scene.CreateEntity("Operator_Seat");

    IX_TEST_CHECK(scene.GetEntityCount() == 3);
    IX_TEST_CHECK(std::strcmp(scene.GetRegistry().get<TagComponent>(chassis).name, "CAT797F_Chassis") == 0);

    IX_TEST_CHECK(scene.SetParent(cabin, chassis));
    IX_TEST_CHECK(scene.SetParent(seat, cabin));

    // Guard against self-parenting and cycles
    IX_TEST_CHECK(!scene.SetParent(chassis, chassis));
    IX_TEST_CHECK(!scene.SetParent(chassis, seat));
    IX_TEST_CHECK(scene.IsDescendantOf(seat, chassis));

    auto& chassisTr = scene.GetRegistry().get<TransformComponent>(chassis);
    auto& cabinTr   = scene.GetRegistry().get<TransformComponent>(cabin);
    auto& seatTr    = scene.GetRegistry().get<TransformComponent>(seat);

    chassisTr.local.position = Vec3{10.0f, 0.0f, 0.0f};
    cabinTr.local.position   = Vec3{0.0f, 4.0f, 0.0f};
    seatTr.local.position    = Vec3{0.0f, 0.5f, -1.0f};

    scene.MarkTransformDirty(chassis);
    scene.UpdateWorldTransforms();

    const Vec3 seatWorldPos = Vec3(seatTr.worldMatrix * Vec4{0.0f, 0.0f, 0.0f, 1.0f});
    IX_TEST_CHECK(math::ApproxEqual(seatWorldPos, Vec3{10.0f, 4.5f, -1.0f}, 1e-4f));

    // Reparent seat directly to chassis and re-evaluate
    IX_TEST_CHECK(scene.SetParent(seat, chassis));
    scene.UpdateWorldTransforms();

    const Vec3 reparentedPos = Vec3(seatTr.worldMatrix * Vec4{0.0f, 0.0f, 0.0f, 1.0f});
    IX_TEST_CHECK(math::ApproxEqual(reparentedPos, Vec3{10.0f, 0.5f, -1.0f}, 1e-4f));
    IX_TEST_CHECK(scene.GetRegistry().get<RelationshipComponent>(chassis).childCount == 2);
    IX_TEST_CHECK(scene.GetRegistry().get<RelationshipComponent>(cabin).childCount == 0);
}

void TestSubtreeDestruction() {
    Scene scene{};

    const Entity root   = scene.CreateEntity("Root");
    const Entity branch = scene.CreateEntity("Branch");
    const Entity leafA  = scene.CreateEntity("LeafA");
    const Entity leafB  = scene.CreateEntity("LeafB");

    IX_TEST_CHECK(scene.SetParent(branch, root));
    IX_TEST_CHECK(scene.SetParent(leafA, branch));
    IX_TEST_CHECK(scene.SetParent(leafB, branch));
    IX_TEST_CHECK(scene.GetEntityCount() == 4);

    // Destroying branch must destroy leafA and leafB while keeping root valid
    scene.DestroyEntity(branch);

    IX_TEST_CHECK(scene.IsValid(root));
    IX_TEST_CHECK(!scene.IsValid(branch));
    IX_TEST_CHECK(!scene.IsValid(leafA));
    IX_TEST_CHECK(!scene.IsValid(leafB));
    IX_TEST_CHECK(scene.GetEntityCount() == 1);
    IX_TEST_CHECK(scene.GetRegistry().get<RelationshipComponent>(root).childCount == 0);
    IX_TEST_CHECK(scene.GetRegistry().get<RelationshipComponent>(root).firstChild == kNullEntity);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Engine ECS & Hierarchy test suite...");

    TestHierarchyAndTransformPropagation();
    TestSubtreeDestruction();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL SCENE TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "SCENE TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}