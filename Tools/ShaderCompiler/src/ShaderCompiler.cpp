#include "ixion/tools/ShaderCompiler.h"
#include "ixion/core/Log.h"

#if defined(_MSC_VER)
    #pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wall"
    #pragma GCC diagnostic ignored "-Wextra"
#endif

#include <shaderc/shaderc.hpp>

#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>

namespace ixion::tools {
namespace {

constexpr u32 kSpirvMagic = 0x07230203U;

shaderc_shader_kind ToShadercKind(ShaderStage stage) noexcept {
    switch (stage) {
        case ShaderStage::Vertex:   return shaderc_glsl_vertex_shader;
        case ShaderStage::Fragment: return shaderc_glsl_fragment_shader;
        case ShaderStage::Compute:  return shaderc_glsl_compute_shader;
    }
    return shaderc_glsl_vertex_shader;
}

bool ReadTextFile(const std::filesystem::path& path, std::string& outText) noexcept {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    outText.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad();
}

bool ReadSpirvFile(const std::filesystem::path& path, std::vector<u32>& outWords) noexcept {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }

    const std::streamsize sizeBytes = file.tellg();
    if (sizeBytes <= 0 || (sizeBytes % 4) != 0) {
        return false;
    }

    outWords.resize(static_cast<usize>(sizeBytes / 4));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(outWords.data()), sizeBytes);
    return file.good() && !outWords.empty() && outWords[0] == kSpirvMagic;
}

bool WriteSpirvFile(const std::filesystem::path& path, const std::vector<u32>& words) noexcept {
    if (words.empty()) {
        return false;
    }

    std::error_code ec{};
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return false;
        }
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }

    file.write(reinterpret_cast<const char*>(words.data()),
               static_cast<std::streamsize>(words.size() * sizeof(u32)));
    return file.good();
}

} // namespace

const char* ToString(ShaderStage stage) noexcept {
    switch (stage) {
        case ShaderStage::Vertex:   return "Vertex";
        case ShaderStage::Fragment: return "Fragment";
        case ShaderStage::Compute:  return "Compute";
    }
    return "Unknown";
}

bool InferShaderStageFromExtension(const std::filesystem::path& path, ShaderStage& outStage) noexcept {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    if (ext == ".vert") {
        outStage = ShaderStage::Vertex;
        return true;
    }
    if (ext == ".frag") {
        outStage = ShaderStage::Fragment;
        return true;
    }
    if (ext == ".comp") {
        outStage = ShaderStage::Compute;
        return true;
    }
    return false;
}

ShaderCompileResult ShaderCompiler::CompileGlslToSpirv(std::string_view glslSource,
                                                       ShaderStage stage,
                                                       const ShaderCompileOptions& options) noexcept {
    ShaderCompileResult result{};
    if (glslSource.empty()) {
        result.errorMessage = "Empty GLSL source provided.";
        return result;
    }

    shaderc::Compiler compiler{};
    if (!compiler.IsValid()) {
        result.errorMessage = "shaderc::Compiler failed to initialize.";
        return result;
    }

    shaderc::CompileOptions compileOpts{};
    compileOpts.SetTargetEnvironment(
        shaderc_target_env_vulkan,
        options.targetVulkan13 ? shaderc_env_version_vulkan_1_3 : shaderc_env_version_vulkan_1_2);
    compileOpts.SetTargetSpirv(options.targetVulkan13 ? shaderc_spirv_version_1_6 : shaderc_spirv_version_1_5);
    compileOpts.SetOptimizationLevel(
        options.optimize ? shaderc_optimization_level_performance : shaderc_optimization_level_zero);

    if (options.generateDebugInfo) {
        compileOpts.SetGenerateDebugInfo();
    }

    for (const ShaderMacro& macro : options.macros) {
        if (macro.name.empty()) {
            continue;
        }
        if (macro.value.empty()) {
            compileOpts.AddMacroDefinition(macro.name);
        } else {
            compileOpts.AddMacroDefinition(macro.name, macro.value);
        }
    }

    const std::string sourceName = options.sourceName.empty() ? "shader.glsl" : options.sourceName;
    const std::string entryPoint = options.entryPoint.empty() ? "main" : options.entryPoint;

    const shaderc::SpvCompilationResult module = compiler.CompileGlslToSpv(
        glslSource.data(),
        glslSource.size(),
        ToShadercKind(stage),
        sourceName.c_str(),
        entryPoint.c_str(),
        compileOpts);

    result.warningCount = static_cast<u32>(module.GetNumWarnings());

    if (module.GetCompilationStatus() != shaderc_compilation_status_success) {
        result.success      = false;
        result.errorMessage = module.GetErrorMessage();
        return result;
    }

    result.spirv.assign(module.cbegin(), module.cend());
    if (result.spirv.empty() || result.spirv[0] != kSpirvMagic) {
        result.success      = false;
        result.errorMessage = "Generated SPIR-V binary is empty or has an invalid magic number.";
        result.spirv.clear();
        return result;
    }

    result.success = true;
    return result;
}

ShaderCompileResult ShaderCompiler::CompileGlslFileToSpirv(const std::filesystem::path& inputPath,
                                                           ShaderStage stage,
                                                           const ShaderCompileOptions& options) noexcept {
    ShaderCompileResult result{};
    std::string sourceText{};
    if (!ReadTextFile(inputPath, sourceText)) {
        result.errorMessage = "Failed to read GLSL file: " + inputPath.string();
        return result;
    }

    ShaderCompileOptions fileOpts = options;
    if (fileOpts.sourceName.empty() || fileOpts.sourceName == "shader.glsl") {
        fileOpts.sourceName = inputPath.filename().string();
    }

    return CompileGlslToSpirv(sourceText, stage, fileOpts);
}

ShaderCompileResult ShaderCompiler::CompileGlslFileToSpvFile(const std::filesystem::path& inputPath,
                                                             const std::filesystem::path& outputPath,
                                                             ShaderStage stage,
                                                             const ShaderCompileOptions& options,
                                                             bool skipIfUpToDate) noexcept {
    ShaderCompileResult result{};

    std::error_code ec{};
    if (!std::filesystem::exists(inputPath, ec) || ec) {
        result.errorMessage = "Input GLSL file does not exist: " + inputPath.string();
        return result;
    }

    // Timestamp-based cache check (only when no custom macros alter the output)
    if (skipIfUpToDate && options.macros.empty() && std::filesystem::exists(outputPath, ec) && !ec) {
        const auto inTime  = std::filesystem::last_write_time(inputPath, ec);
        const auto outTime = std::filesystem::last_write_time(outputPath, ec);
        if (!ec && outTime >= inTime) {
            if (ReadSpirvFile(outputPath, result.spirv)) {
                result.success   = true;
                result.wasCached = true;
                return result;
            }
        }
    }

    result = CompileGlslFileToSpirv(inputPath, stage, options);
    if (!result.success) {
        return result;
    }

    if (!WriteSpirvFile(outputPath, result.spirv)) {
        result.success      = false;
        result.errorMessage = "Failed to write SPIR-V output file: " + outputPath.string();
        return result;
    }

    IX_LOG_INFO("ShaderCompiler", "Compiled '%s' (%s) -> '%s' (%zu bytes, opt=%s, debug=%s)",
                inputPath.filename().string().c_str(),
                ToString(stage),
                outputPath.filename().string().c_str(),
                result.spirv.size() * sizeof(u32),
                options.optimize ? "ON" : "OFF",
                options.generateDebugInfo ? "ON" : "OFF");
    return result;
}

} // namespace ixion::tools