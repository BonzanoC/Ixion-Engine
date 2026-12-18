#include "ixion/core/MathTypes.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/MeshOptimizer.h"
#include "ixion/engine/MeshletData.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <string>

using namespace ixion;

namespace {

// Explicit ABI layout checks matching std430 SSBO expectations
static_assert(sizeof(MeshletDescriptor) == 64 && alignof(MeshletDescriptor) == 16,
              "MeshletDescriptor must be 64 bytes with 16-byte alignment");
static_assert(offsetof(MeshletDescriptor, vertexOffset) == 0,
              "MeshletDescriptor::vertexOffset offset mismatch");
static_assert(offsetof(MeshletDescriptor, triangleOffset) == 4,
              "MeshletDescriptor::triangleOffset offset mismatch");
static_assert(offsetof(MeshletDescriptor, vertexCount) == 8,
              "MeshletDescriptor::vertexCount offset mismatch");
static_assert(offsetof(MeshletDescriptor, triangleCount) == 12,
              "MeshletDescriptor::triangleCount offset mismatch");
static_assert(offsetof(MeshletDescriptor, boundingSphere) == 16,
              "MeshletDescriptor::boundingSphere offset mismatch");
static_assert(offsetof(MeshletDescriptor, coneApexAndCutoff) == 32,
              "MeshletDescriptor::coneApexAndCutoff offset mismatch");
static_assert(offsetof(MeshletDescriptor, coneAxisAndPad) == 48,
              "MeshletDescriptor::coneAxisAndPad offset mismatch");

static_assert(sizeof(MeshLodLevel) == 24 && alignof(MeshLodLevel) == 4,
              "MeshLodLevel must be 24 bytes with 4-byte alignment");
static_assert(offsetof(MeshLodLevel, indexOffset) == 0,
              "MeshLodLevel::indexOffset offset mismatch");
static_assert(offsetof(MeshLodLevel, indexCount) == 4,
              "MeshLodLevel::indexCount offset mismatch");
static_assert(offsetof(MeshLodLevel, meshletOffset) == 8,
              "MeshLodLevel::meshletOffset offset mismatch");
static_assert(offsetof(MeshLodLevel, meshletCount) == 12,
              "MeshLodLevel::meshletCount offset mismatch");
static_assert(offsetof(MeshLodLevel, screenError) == 16,
              "MeshLodLevel::screenError offset mismatch");
static_assert(offsetof(MeshLodLevel, reserved) == 20,
              "MeshLodLevel::reserved offset mismatch");

int g_failedChecks = 0;

void Check(bool condition, const char* expr, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", expr, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

bool Vec3NearlyEqual(const Vec3& a, const Vec3& b, f32 eps) noexcept {
    return std::fabs(a.x - b.x) <= eps &&
           std::fabs(a.y - b.y) <= eps &&
           std::fabs(a.z - b.z) <= eps;
}

void TestDenseUvSphereMesh(OptimizedMeshData& outSphereOptimized) {
    const MeshData sphere = CreateUvSphereMesh(32U, 64U, 0.5f);
    IX_TEST_CHECK(sphere.IsValid());
    IX_TEST_CHECK(sphere.indices.size() % 3U == 0U);

    MeshOptimizeOptions options{};
    std::string         error{};
    const bool          built = BuildOptimizedMesh(sphere, outSphereOptimized, options, &error);
    IX_TEST_CHECK(built);
    IX_TEST_CHECK(error.empty());
    IX_TEST_CHECK(outSphereOptimized.IsValid());

    std::string valError{};
    IX_TEST_CHECK(ValidateOptimizedMeshIntegrity(outSphereOptimized, &valError));
    IX_TEST_CHECK(valError.empty());

    // Verify LOD chain count, strict triangle reduction, and monotonic screenError
    const u32 lodCount = outSphereOptimized.GetLodCount();
    IX_TEST_CHECK(lodCount >= 3U);
    IX_TEST_CHECK(lodCount <= kMaxMeshLodLevels);
    IX_TEST_CHECK(outSphereOptimized.lods[0].screenError == 0.0f);
    IX_TEST_CHECK(outSphereOptimized.lods[0].indexCount == static_cast<u32>(sphere.indices.size()));

    std::printf("[MeshletTests] Dense UvSphere(32,64): srcVerts=%zu optVerts=%zu lods=%u totalMeshlets=%u gpuBytes=%zu\n",
                sphere.vertices.size(),
                outSphereOptimized.vertices.size(),
                lodCount,
                outSphereOptimized.GetTotalMeshletCount(),
                outSphereOptimized.EstimateGpuBytes());

    for (u32 lodIdx = 0U; lodIdx < lodCount; ++lodIdx) {
        const MeshLodLevel& lod = outSphereOptimized.lods[lodIdx];
        IX_TEST_CHECK(lod.indexCount > 0U);
        IX_TEST_CHECK((lod.indexCount % 3U) == 0U);
        IX_TEST_CHECK(lod.meshletCount > 0U);

        if (lodIdx > 0U) {
            const MeshLodLevel& prev = outSphereOptimized.lods[lodIdx - 1U];
            IX_TEST_CHECK(lod.indexCount < prev.indexCount);
            IX_TEST_CHECK(lod.screenError >= prev.screenError);
        }

        u32 reconstructedTris = 0U;
        for (u32 m = 0U; m < lod.meshletCount; ++m) {
            const MeshletDescriptor& desc = outSphereOptimized.meshlets[lod.meshletOffset + m];
            IX_TEST_CHECK(desc.vertexCount > 0U && desc.vertexCount <= kMaxMeshletVertices);
            IX_TEST_CHECK(desc.triangleCount > 0U && desc.triangleCount <= kMaxMeshletTriangles);
            IX_TEST_CHECK((desc.triangleOffset % 4U) == 0U);
            IX_TEST_CHECK(desc.boundingSphere.w > 0.0f);
            reconstructedTris += desc.triangleCount;
        }
        IX_TEST_CHECK(reconstructedTris == lod.indexCount / 3U);

        std::printf("  LOD%u: tris=%u meshlets=%u screenError=%.6f\n",
                    lodIdx,
                    lod.indexCount / 3U,
                    lod.meshletCount,
                    static_cast<double>(lod.screenError));
    }

    // Verify AABB preservation within 1e-4f and positive bounding sphere radius
    IX_TEST_CHECK(Vec3NearlyEqual(outSphereOptimized.localBounds.min, sphere.localBounds.min, 1e-4f));
    IX_TEST_CHECK(Vec3NearlyEqual(outSphereOptimized.localBounds.max, sphere.localBounds.max, 1e-4f));
    IX_TEST_CHECK(outSphereOptimized.boundingSphere.w > 0.0f);
    IX_TEST_CHECK(outSphereOptimized.EstimateGpuBytes() > 0U);
}

void TestSmallUnitCubeMesh() {
    const MeshData cube = CreateUnitCubeMesh();
    IX_TEST_CHECK(cube.IsValid());
    IX_TEST_CHECK(cube.indices.size() == 36U);

    OptimizedMeshData optimized{};
    std::string       error{};
    const bool        built = BuildOptimizedMesh(cube, optimized, {}, &error);
    IX_TEST_CHECK(built);
    IX_TEST_CHECK(error.empty());
    IX_TEST_CHECK(optimized.IsValid());
    IX_TEST_CHECK(ValidateOptimizedMeshIntegrity(optimized, &error));
    IX_TEST_CHECK(error.empty());

    // Respects minTrianglesForNextLod (64): 12-triangle cube remains at 1 LOD
    IX_TEST_CHECK(optimized.GetLodCount() == 1U);
    IX_TEST_CHECK(optimized.lods[0].indexCount == 36U);
    IX_TEST_CHECK(optimized.lods[0].screenError == 0.0f);

    u32 reconstructedTris = 0U;
    for (u32 m = 0U; m < optimized.lods[0].meshletCount; ++m) {
        const MeshletDescriptor& desc = optimized.meshlets[optimized.lods[0].meshletOffset + m];
        IX_TEST_CHECK((desc.triangleOffset % 4U) == 0U);
        IX_TEST_CHECK(desc.boundingSphere.w > 0.0f);
        reconstructedTris += desc.triangleCount;
    }
    IX_TEST_CHECK(reconstructedTris == 12U);

    IX_TEST_CHECK(Vec3NearlyEqual(optimized.localBounds.min, cube.localBounds.min, 1e-4f));
    IX_TEST_CHECK(Vec3NearlyEqual(optimized.localBounds.max, cube.localBounds.max, 1e-4f));

    std::printf("[MeshletTests] Small UnitCube: srcVerts=%zu optVerts=%zu lods=%u meshlets=%u tris=%u\n",
                cube.vertices.size(),
                optimized.vertices.size(),
                optimized.GetLodCount(),
                optimized.GetTotalMeshletCount(),
                reconstructedTris);
}

void TestLodSelectionAndHysteresis(const OptimizedMeshData& sphereOpt) {
    IX_TEST_CHECK(sphereOpt.GetLodCount() >= 3U);

    constexpr f32 kWorldScale    = 1.0f;
    constexpr f32 kFovY          = math::ToRadians(60.0f);
    constexpr f32 kViewportH     = 1080.0f;
    constexpr f32 kMaxPixelError = 1.5f;
    constexpr f32 kHysteresis    = 0.15f;

    // Very close -> LOD 0
    const u32 nearLod = SelectMeshLodByProjectedError(
        sphereOpt, 0.05f, kWorldScale, kFovY, kViewportH, kMaxPixelError, 0U, kHysteresis);
    IX_TEST_CHECK(nearLod == 0U);

    // Very far -> coarsest LOD
    const u32 lastLodIdx = sphereOpt.GetLodCount() - 1U;
    const u32 farLod     = SelectMeshLodByProjectedError(
        sphereOpt, 50000.0f, kWorldScale, kFovY, kViewportH, kMaxPixelError, 0U, kHysteresis);
    IX_TEST_CHECK(farLod == lastLodIdx);

    // Hysteresis around the LOD0 <-> LOD1 transition
    const f32 lod1Err = sphereOpt.lods[1].screenError;
    IX_TEST_CHECK(lod1Err > 0.0f);

    const f32 projFactor     = kViewportH / (2.0f * std::tan(kFovY * 0.5f));
    const f32 transitionDist = (lod1Err * kWorldScale * projFactor) / kMaxPixelError;

    // Right at transitionDist, projected error == kMaxPixelError (inside the hysteresis deadband)
    const u32 stayAt0 = SelectMeshLodByProjectedError(
        sphereOpt, transitionDist, kWorldScale, kFovY, kViewportH, kMaxPixelError, 0U, kHysteresis);
    const u32 stayAt1 = SelectMeshLodByProjectedError(
        sphereOpt, transitionDist, kWorldScale, kFovY, kViewportH, kMaxPixelError, 1U, kHysteresis);
    IX_TEST_CHECK(stayAt0 == 0U);
    IX_TEST_CHECK(stayAt1 == 1U);

    // Moving past the lower threshold (errPx = 0.80 * maxPixelError < 0.85 * maxPixelError) coarsens from 0 -> >=1
    const f32 coarserDist = transitionDist / 0.80f;
    const u32 coarsened   = SelectMeshLodByProjectedError(
        sphereOpt, coarserDist, kWorldScale, kFovY, kViewportH, kMaxPixelError, 0U, kHysteresis);
    IX_TEST_CHECK(coarsened >= 1U);

    // Moving closer past the upper threshold (errPx = 1.25 * maxPixelError > 1.15 * maxPixelError) refines 1 -> 0
    const f32 finerDist = transitionDist / 1.25f;
    const u32 refined   = SelectMeshLodByProjectedError(
        sphereOpt, finerDist, kWorldScale, kFovY, kViewportH, kMaxPixelError, 1U, kHysteresis);
    IX_TEST_CHECK(refined == 0U);
}

void TestNegativeInputsAndValidator() {
    // 1. Empty mesh
    {
        MeshData          empty{};
        OptimizedMeshData out{};
        std::string       err{};
        IX_TEST_CHECK(!BuildOptimizedMesh(empty, out, {}, &err));
        IX_TEST_CHECK(!err.empty());
        IX_TEST_CHECK(!out.IsValid());
    }

    // 2. Index count not a multiple of 3
    {
        MeshData          badIdx = CreateUnitCubeMesh();
        badIdx.indices.pop_back();
        OptimizedMeshData out{};
        std::string       err{};
        IX_TEST_CHECK(!BuildOptimizedMesh(badIdx, out, {}, &err));
        IX_TEST_CHECK(!err.empty());
        IX_TEST_CHECK(!out.IsValid());
    }

    // 3. Out-of-range index (>= vertices.size())
    {
        MeshData badOob = CreateUnitCubeMesh();
        badOob.indices[0] = static_cast<u32>(badOob.vertices.size());
        OptimizedMeshData out{};
        std::string       err{};
        IX_TEST_CHECK(!BuildOptimizedMesh(badOob, out, {}, &err));
        IX_TEST_CHECK(!err.empty());
        IX_TEST_CHECK(!out.IsValid());
    }

    // 4. Vertex with NaN position
    {
        MeshData badNan = CreateUnitCubeMesh();
        badNan.vertices[0].position.x = std::numeric_limits<f32>::quiet_NaN();
        OptimizedMeshData out{};
        std::string       err{};
        IX_TEST_CHECK(!BuildOptimizedMesh(badNan, out, {}, &err));
        IX_TEST_CHECK(!err.empty());
        IX_TEST_CHECK(!out.IsValid());
    }

    // 5. Vertex with Inf position
    {
        MeshData badInf = CreateUnitCubeMesh();
        badInf.vertices[0].position.y = std::numeric_limits<f32>::infinity();
        OptimizedMeshData out{};
        std::string       err{};
        IX_TEST_CHECK(!BuildOptimizedMesh(badInf, out, {}, &err));
        IX_TEST_CHECK(!err.empty());
        IX_TEST_CHECK(!out.IsValid());
    }

    // 6. Validator detects misaligned triangleOffset
    {
        MeshData          cube = CreateUnitCubeMesh();
        OptimizedMeshData opt{};
        std::string       err{};
        IX_TEST_CHECK(BuildOptimizedMesh(cube, opt, {}, &err));
        opt.meshlets[0].triangleOffset = 1U;
        IX_TEST_CHECK(!ValidateOptimizedMeshIntegrity(opt, &err));
        IX_TEST_CHECK(!err.empty());
    }
}

} // namespace

int main() {
    OptimizedMeshData sphereOpt{};
    TestDenseUvSphereMesh(sphereOpt);
    TestSmallUnitCubeMesh();
    TestLodSelectionAndHysteresis(sphereOpt);
    TestNegativeInputsAndValidator();

    if (g_failedChecks != 0) {
        std::fprintf(stderr, "[IxionMeshletTests] FAILED (%d check(s) failed)\n", g_failedChecks);
        return 1;
    }

    std::printf("[IxionMeshletTests] ALL CHECKS PASSED\n");
    return 0;
}
