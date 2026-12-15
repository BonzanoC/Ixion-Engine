#pragma once

#include "ixion/core/Types.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ixion::tools {

enum class ShaderStage : u8 {
    Vertex = 0,
    Fragment,
    Compute
};

struct ShaderMacro {
    std::string name{};
    std::string value{};
};

struct ShaderCompileOptions {
    std::string              sourceName{"shader.glsl"};
    std::string              entryPoint{"main"};
    std::vector<ShaderMacro> macros{};
#if defined(NDEBUG)
    bool                     optimize          = true;
    bool                     generateDebugInfo = false;
#else
    bool                     optimize          = false;
    bool                     generateDebugInfo = true;
#endif
    bool                     targetVulkan13    = true;
};

struct ShaderCompileResult {
    bool             success      = false;
    bool             wasCached    = false;
    std::vector<u32> spirv{};
    std::string      errorMessage{};
    u32              warningCount = 0;
};

const char* ToString(ShaderStage stage) noexcept;
bool        InferShaderStageFromExtension(const std::filesystem::path& path, ShaderStage& outStage) noexcept;

class ShaderCompiler {
public:
    static ShaderCompileResult CompileGlslToSpirv(std::string_view glslSource,
                                                  ShaderStage stage,
                                                  const ShaderCompileOptions& options = {}) noexcept;

    static ShaderCompileResult CompileGlslFileToSpirv(const std::filesystem::path& inputPath,
                                                      ShaderStage stage,
                                                      const ShaderCompileOptions& options = {}) noexcept;

    static ShaderCompileResult CompileGlslFileToSpvFile(const std::filesystem::path& inputPath,
                                                        const std::filesystem::path& outputPath,
                                                        ShaderStage stage,
                                                        const ShaderCompileOptions& options = {},
                                                        bool skipIfUpToDate = true) noexcept;
};

} // namespace ixion::tools