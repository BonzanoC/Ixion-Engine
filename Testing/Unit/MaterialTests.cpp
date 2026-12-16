#include "ixion/core/Log.h"
#include "ixion/core/MathUtils.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Material.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstddef>
#include <cstdio>
#include <limits>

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

void TestStd140AbiLayouts() {
    static_assert(sizeof(SceneUniformData) == 240 && alignof(SceneUniformData) == 16);
    static_assert(offsetof(SceneUniformData, view) == 0);
    static_assert(offsetof(SceneUniformData, proj) == 64);
    static_assert(offsetof(SceneUniformData, viewProj) == 128);
    static_assert(offsetof(SceneUniformData, cameraPosition) == 192);
    static_assert(offsetof(SceneUniformData, sunDirection) == 208);
    static_assert(offsetof(SceneUniformData, sunColor) == 224);

    static_assert(sizeof(MaterialUniformData) == 48 && alignof(MaterialUniformData) == 16);
    static_assert(offsetof(MaterialUniformData, baseColorFactor) == 0);
    static_assert(offsetof(MaterialUniformData, emissiveFactor) == 16);
    static_assert(offsetof(MaterialUniformData, metallicFactor) == 32);
    static_assert(offsetof(MaterialUniformData, roughnessFactor) == 36);
    static_assert(offsetof(MaterialUniformData, alphaCutoff) == 40);
    static_assert(offsetof(MaterialUniformData, flags) == 44);

    static_assert(sizeof(ObjectPushConstants) == 128 && alignof(ObjectPushConstants) == 16);
    static_assert(offsetof(ObjectPushConstants, model) == 0);
    static_assert(offsetof(ObjectPushConstants, normalMatrix) == 64);
}

void TestMaterialSanitizeAndPacking() {
    MaterialData mat{};
    mat.baseColorFactor = Vec4{-0.5f, 2.0f, std::numeric_limits<f32>::quiet_NaN(), 0.75f};
    mat.emissiveFactor  = Vec3{-1.0f, 3.5f, std::numeric_limits<f32>::infinity()};
    mat.metallicFactor  = 1.8f;
    mat.roughnessFactor = 0.0f; // Must clamp to 0.04f to prevent GGX singularity
    mat.alphaCutoff     = -0.2f;
    mat.alphaMode       = MaterialAlphaMode::Mask;
    mat.doubleSided     = true;
    mat.debugLambert    = true;

    const MaterialUniformData gpu = PackMaterialUniform(
        mat, MaterialFlags::HasBaseColorMap | MaterialFlags::HasNormalMap);

    IX_TEST_CHECK(math::ApproxEqual(gpu.baseColorFactor, Vec4{0.0f, 1.0f, 1.0f, 0.75f}));
    IX_TEST_CHECK(math::ApproxEqual(gpu.emissiveFactor, Vec4{0.0f, 3.5f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(gpu.metallicFactor, 1.0f));
    IX_TEST_CHECK(math::ApproxEqual(gpu.roughnessFactor, kMinMaterialRoughness));
    IX_TEST_CHECK(math::ApproxEqual(gpu.alphaCutoff, 0.0f));

    const MaterialFlags packedFlags = static_cast<MaterialFlags>(gpu.flags);
    IX_TEST_CHECK(HasFlag(packedFlags, MaterialFlags::HasBaseColorMap));
    IX_TEST_CHECK(HasFlag(packedFlags, MaterialFlags::HasNormalMap));
    IX_TEST_CHECK(!HasFlag(packedFlags, MaterialFlags::HasMetallicRoughnessMap));
    IX_TEST_CHECK(HasFlag(packedFlags, MaterialFlags::DoubleSided));
    IX_TEST_CHECK(HasFlag(packedFlags, MaterialFlags::AlphaMask));
    IX_TEST_CHECK(HasFlag(packedFlags, MaterialFlags::DebugLambert));

    // NaN roughness falls back to safe 0.5f; occlusionStrength clamps to [0, 1] and NaN -> 1.0f
    MaterialData nanMat{};
    nanMat.roughnessFactor   = std::numeric_limits<f32>::quiet_NaN();
    nanMat.metallicFactor    = std::numeric_limits<f32>::quiet_NaN();
    nanMat.occlusionStrength = std::numeric_limits<f32>::quiet_NaN();
    nanMat.Sanitize();
    IX_TEST_CHECK(math::ApproxEqual(nanMat.roughnessFactor, 0.5f));
    IX_TEST_CHECK(math::ApproxEqual(nanMat.metallicFactor, 0.0f));
    IX_TEST_CHECK(math::ApproxEqual(nanMat.occlusionStrength, 1.0f));

    MaterialData aoClampLow{};
    aoClampLow.occlusionStrength = -0.5f;
    aoClampLow.Sanitize();
    IX_TEST_CHECK(math::ApproxEqual(aoClampLow.occlusionStrength, 0.0f));

    MaterialData aoClampHigh{};
    aoClampHigh.occlusionStrength = 2.5f;
    aoClampHigh.Sanitize();
    IX_TEST_CHECK(math::ApproxEqual(aoClampHigh.occlusionStrength, 1.0f));

    IX_TEST_CHECK(HasFlag(MaterialFlags::HasOcclusionMap, MaterialFlags::HasOcclusionMap));
    IX_TEST_CHECK(static_cast<u32>(MaterialFlags::HasOcclusionMap) == (1U << 7));
}

void TestSceneAndObjectUniformBuilders() {
    Camera cam{};
    cam.SetPosition(Vec3{2.0f, 4.0f, 6.0f});
    cam.LookAt(Vec3{0.0f, 0.0f, 0.0f});

    // Normalized sun direction
    const SceneUniformData scene = BuildSceneUniform(
        cam, Vec3{3.0f, 4.0f, 0.0f}, Vec3{1.0f, 0.9f, 0.8f}, 2.5f, 0.2f, 12.5f);
    IX_TEST_CHECK(math::ApproxEqual(scene.cameraPosition, Vec4{2.0f, 4.0f, 6.0f, 12.5f}));
    IX_TEST_CHECK(math::ApproxEqual(Vec3{scene.sunDirection}, Vec3{0.6f, 0.8f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(scene.sunDirection.w, 2.5f));
    IX_TEST_CHECK(math::ApproxEqual(scene.sunColor, Vec4{1.0f, 0.9f, 0.8f, 0.2f}));

    // Zero sun direction -> safe fallback {0, 1, 0}
    const SceneUniformData zeroSun = BuildSceneUniform(
        cam, Vec3{0.0f, 0.0f, 0.0f}, Vec3{1.0f, 1.0f, 1.0f}, 1.0f, 0.1f, 0.0f);
    IX_TEST_CHECK(math::ApproxEqual(Vec3{zeroSun.sunDirection}, Vec3{0.0f, 1.0f, 0.0f}));

    // Non-uniform scale: transformed normal must remain orthogonal to transformed tangent
    const Mat4 nonUniform = glm::rotate(
        glm::scale(Mat4(1.0f), Vec3{2.0f, 0.5f, 3.0f}),
        math::ToRadians(35.0f),
        Vec3{0.0f, 1.0f, 0.0f});
    const ObjectPushConstants push = BuildObjectPushConstants(nonUniform);

    const Vec3 localNormal  = glm::normalize(Vec3{1.0f, 1.0f, 0.0f});
    const Vec3 localTangent = glm::normalize(Vec3{-1.0f, 1.0f, 0.0f});
    IX_TEST_CHECK(math::ApproxEqual(glm::dot(localNormal, localTangent), 0.0f, 1e-5f));

    const Vec3 worldTangent = glm::normalize(Mat3(push.model) * localTangent);
    const Vec3 worldNormal  = glm::normalize(Mat3(push.normalMatrix) * localNormal);
    IX_TEST_CHECK(math::ApproxEqual(glm::dot(worldTangent, worldNormal), 0.0f, 1e-4f));

    // Singular matrix (scale = 0) -> normalMatrix falls back cleanly to identity without NaNs
    const Mat4 singular = glm::scale(Mat4(1.0f), Vec3{0.0f, 1.0f, 1.0f});
    const ObjectPushConstants singularPush = BuildObjectPushConstants(singular);
    IX_TEST_CHECK(math::ApproxEqual(Vec4{singularPush.normalMatrix[0]}, Vec4{1.0f, 0.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(Vec4{singularPush.normalMatrix[1]}, Vec4{0.0f, 1.0f, 0.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(Vec4{singularPush.normalMatrix[2]}, Vec4{0.0f, 0.0f, 1.0f, 0.0f}));
    IX_TEST_CHECK(math::ApproxEqual(Vec4{singularPush.normalMatrix[3]}, Vec4{0.0f, 0.0f, 0.0f, 1.0f}));
}

void TestFallbackImageGenerators() {
    const ImageData white = CreateDefaultWhiteImage();
    IX_TEST_CHECK(white.IsValid());
    IX_TEST_CHECK(white.width == 1 && white.height == 1 && white.channels == 4);
    IX_TEST_CHECK(white.pixels[0] == 255 && white.pixels[1] == 255 && white.pixels[2] == 255 && white.pixels[3] == 255);

    const ImageData flatNormal = CreateDefaultFlatNormalImage();
    IX_TEST_CHECK(flatNormal.IsValid());
    IX_TEST_CHECK(flatNormal.pixels[0] == 128 && flatNormal.pixels[1] == 128 &&
                  flatNormal.pixels[2] == 255 && flatNormal.pixels[3] == 255);

    const ImageData mr = CreateDefaultMetallicRoughnessImage();
    IX_TEST_CHECK(mr.IsValid());
    IX_TEST_CHECK(mr.pixels[0] == 255 && mr.pixels[1] == 255 && mr.pixels[2] == 255 && mr.pixels[3] == 255);

    const ImageData checker = CreateCheckerboardImage(16, 16, 4);
    IX_TEST_CHECK(checker.IsValid());
    IX_TEST_CHECK(checker.width == 16 && checker.height == 16 && checker.channels == 4);
    // Cell (0,0) vs Cell (4,0) must have contrasting luminance
    IX_TEST_CHECK(checker.pixels[0] != checker.pixels[4U * 4U]);
    IX_TEST_CHECK(checker.pixels[3] == 255);

    // Reject zero dimensions or cellSize
    IX_TEST_CHECK(!CreateCheckerboardImage(0, 16, 4).IsValid());
    IX_TEST_CHECK(!CreateCheckerboardImage(16, 0, 4).IsValid());
    IX_TEST_CHECK(!CreateCheckerboardImage(16, 16, 0).IsValid());
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Engine Material, std140 GPU Blocks & Fallback Texture test suite...");

    TestStd140AbiLayouts();
    TestMaterialSanitizeAndPacking();
    TestSceneAndObjectUniformBuilders();
    TestFallbackImageGenerators();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL MATERIAL TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "MATERIAL TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}
