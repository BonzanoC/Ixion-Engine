#include "ixion/core/Log.h"
#include "ixion/tools/ShaderCompiler.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ixion;
using namespace ixion::tools;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

constexpr u32 kExpectedSpirvMagic = 0x07230203U;

void TestValidVertexAndFragmentCompilation() {
    constexpr const char* kVertGlsl = R"(
#version 450
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec3 inColor;
layout(location = 0) out vec3 fragColor;
void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    fragColor = inColor;
}
)";

    constexpr const char* kFragGlsl = R"(
#version 450
layout(location = 0) in vec3 fragColor;
layout(location = 0) out vec4 outColor;
void main() {
    outColor = vec4(fragColor, 1.0);
}
)";

    ShaderCompileOptions debugOpts{};
    debugOpts.sourceName        = "unit_test.vert";
    debugOpts.optimize          = false;
    debugOpts.generateDebugInfo = true;

    const ShaderCompileResult vertRes = ShaderCompiler::CompileGlslToSpirv(kVertGlsl, ShaderStage::Vertex, debugOpts);
    IX_TEST_CHECK(vertRes.success);
    IX_TEST_CHECK(!vertRes.spirv.empty());
    IX_TEST_CHECK(vertRes.spirv[0] == kExpectedSpirvMagic);
    IX_TEST_CHECK(vertRes.errorMessage.empty());

    ShaderCompileOptions releaseOpts{};
    releaseOpts.sourceName        = "unit_test.frag";
    releaseOpts.optimize          = true;
    releaseOpts.generateDebugInfo = false;

    const ShaderCompileResult fragRes = ShaderCompiler::CompileGlslToSpirv(kFragGlsl, ShaderStage::Fragment, releaseOpts);
    IX_TEST_CHECK(fragRes.success);
    IX_TEST_CHECK(!fragRes.spirv.empty());
    IX_TEST_CHECK(fragRes.spirv[0] == kExpectedSpirvMagic);
}

void TestMacroPermutations() {
    constexpr const char* kMacroFrag = R"(
#version 450
layout(location = 0) out vec4 outColor;
void main() {
#ifdef FORCE_ALERT_COLOR
    outColor = vec4(ALERT_R, 0.1, 0.1, 1.0);
#else
    outColor = vec4(0.1, 0.8, 0.2, 1.0);
#endif
}
)";

    ShaderCompileOptions opts{};
    opts.sourceName = "macro_test.frag";
    opts.macros.push_back(ShaderMacro{"FORCE_ALERT_COLOR", {}});
    opts.macros.push_back(ShaderMacro{"ALERT_R", "0.95"});

    const ShaderCompileResult resWithMacros = ShaderCompiler::CompileGlslToSpirv(kMacroFrag, ShaderStage::Fragment, opts);
    IX_TEST_CHECK(resWithMacros.success);
    IX_TEST_CHECK(!resWithMacros.spirv.empty());
    IX_TEST_CHECK(resWithMacros.spirv[0] == kExpectedSpirvMagic);

    // Without ALERT_R defined while FORCE_ALERT_COLOR is defined -> must fail cleanly
    ShaderCompileOptions brokenMacroOpts{};
    brokenMacroOpts.sourceName = "macro_broken.frag";
    brokenMacroOpts.macros.push_back(ShaderMacro{"FORCE_ALERT_COLOR", {}});

    const ShaderCompileResult resMissingVal = ShaderCompiler::CompileGlslToSpirv(kMacroFrag, ShaderStage::Fragment, brokenMacroOpts);
    IX_TEST_CHECK(!resMissingVal.success);
    IX_TEST_CHECK(resMissingVal.spirv.empty());
    IX_TEST_CHECK(!resMissingVal.errorMessage.empty());
}

void TestInvalidSyntaxDiagnostics() {
    constexpr const char* kBrokenGlsl = R"(
#version 450
void main() {
    vec4 bad = vec3(1.0, 2.0, 3.0);
}
)";

    ShaderCompileOptions opts{};
    opts.sourceName = "broken_test.frag";
    const ShaderCompileResult res = ShaderCompiler::CompileGlslToSpirv(kBrokenGlsl, ShaderStage::Fragment, opts);

    IX_TEST_CHECK(!res.success);
    IX_TEST_CHECK(res.spirv.empty());
    IX_TEST_CHECK(!res.errorMessage.empty());
    IX_TEST_CHECK(res.errorMessage.find("broken_test.frag") != std::string::npos);
}

void TestStageInferenceAndDiskCache() {
    ShaderStage stage = ShaderStage::Vertex;
    IX_TEST_CHECK(InferShaderStageFromExtension("triangle.vert", stage) && stage == ShaderStage::Vertex);
    IX_TEST_CHECK(InferShaderStageFromExtension("pbr.FRAG", stage) && stage == ShaderStage::Fragment);
    IX_TEST_CHECK(InferShaderStageFromExtension("cull.comp", stage) && stage == ShaderStage::Compute);
    IX_TEST_CHECK(!InferShaderStageFromExtension("readme.txt", stage));

    const std::filesystem::path tempDir  = std::filesystem::temp_directory_path() / "ixion_shader_compiler_test";
    const std::filesystem::path glslPath = tempDir / "cache_test.comp";
    const std::filesystem::path spvPath  = tempDir / "cache_test.comp.spv";

    std::error_code ec{};
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    {
        std::ofstream out(glslPath, std::ios::binary | std::ios::trunc);
        out << "#version 450\n"
            << "layout(local_size_x = 64) in;\n"
            << "void main() {}\n";
    }

    ShaderCompileOptions opts{};
    opts.optimize = true;

    const ShaderCompileResult first = ShaderCompiler::CompileGlslFileToSpvFile(
        glslPath, spvPath, ShaderStage::Compute, opts, true);
    IX_TEST_CHECK(first.success);
    IX_TEST_CHECK(!first.wasCached);
    IX_TEST_CHECK(std::filesystem::exists(spvPath));

    const ShaderCompileResult second = ShaderCompiler::CompileGlslFileToSpvFile(
        glslPath, spvPath, ShaderStage::Compute, opts, true);
    IX_TEST_CHECK(second.success);
    IX_TEST_CHECK(second.wasCached);
    IX_TEST_CHECK(second.spirv == first.spirv);

    std::filesystem::remove_all(tempDir, ec);
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion ShaderCompiler (GLSL -> SPIR-V) test suite...");

    TestValidVertexAndFragmentCompilation();
    TestMacroPermutations();
    TestInvalidSyntaxDiagnostics();
    TestStageInferenceAndDiskCache();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL SHADER COMPILER TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "SHADER COMPILER TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}