#include "ixion/core/Log.h"
#include "ixion/tools/ShaderCompiler.h"

#include <cstring>
#include <filesystem>
#include <string>

using namespace ixion;
using namespace ixion::tools;

namespace {

void PrintUsage() {
    IX_LOG_INFO("ShaderTool",
                "Usage: IxionShaderTool <input.vert|.frag|.comp> -o <output.spv> [--stage=vert|frag|comp] [-DNAME[=VAL]] [--opt] [--debug] [--force]");
}

bool ParseStageArg(const char* value, ShaderStage& outStage) noexcept {
    if (std::strcmp(value, "vert") == 0) {
        outStage = ShaderStage::Vertex;
        return true;
    }
    if (std::strcmp(value, "frag") == 0) {
        outStage = ShaderStage::Fragment;
        return true;
    }
    if (std::strcmp(value, "comp") == 0) {
        outStage = ShaderStage::Compute;
        return true;
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        PrintUsage();
        return 1;
    }

    std::filesystem::path inputPath{};
    std::filesystem::path outputPath{};
    ShaderStage           stage{};
    bool                  hasExplicitStage = false;
    bool                  forceRecompile   = false;
    ShaderCompileOptions  options{};

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "-o") == 0 && (i + 1) < argc) {
            outputPath = argv[++i];
        } else if (std::strncmp(arg, "--stage=", 8) == 0) {
            if (!ParseStageArg(arg + 8, stage)) {
                IX_LOG_ERROR("ShaderTool", "Invalid stage: %s", arg + 8);
                return 1;
            }
            hasExplicitStage = true;
        } else if (std::strncmp(arg, "-D", 2) == 0 && arg[2] != '\0') {
            const std::string def(arg + 2);
            const usize eqPos = def.find('=');
            if (eqPos == std::string::npos) {
                options.macros.push_back(ShaderMacro{def, {}});
            } else {
                options.macros.push_back(ShaderMacro{def.substr(0, eqPos), def.substr(eqPos + 1)});
            }
        } else if (std::strcmp(arg, "--opt") == 0) {
            options.optimize = true;
        } else if (std::strcmp(arg, "--no-opt") == 0) {
            options.optimize = false;
        } else if (std::strcmp(arg, "--debug") == 0) {
            options.generateDebugInfo = true;
        } else if (std::strcmp(arg, "--force") == 0) {
            forceRecompile = true;
        } else if (arg[0] != '-' && inputPath.empty()) {
            inputPath = arg;
        } else {
            IX_LOG_ERROR("ShaderTool", "Unknown argument: %s", arg);
            PrintUsage();
            return 1;
        }
    }

    if (inputPath.empty()) {
        IX_LOG_ERROR("ShaderTool", "Missing input shader file.");
        PrintUsage();
        return 1;
    }

    if (!hasExplicitStage && !InferShaderStageFromExtension(inputPath, stage)) {
        IX_LOG_ERROR("ShaderTool", "Could not infer shader stage from '%s'; pass --stage=vert|frag|comp.",
                     inputPath.string().c_str());
        return 1;
    }

    if (outputPath.empty()) {
        outputPath = inputPath;
        outputPath += ".spv";
    }

    const ShaderCompileResult res = ShaderCompiler::CompileGlslFileToSpvFile(
        inputPath, outputPath, stage, options, !forceRecompile);

    if (!res.success) {
        IX_LOG_ERROR("ShaderTool", "Compilation failed:\n%s", res.errorMessage.c_str());
        return 1;
    }

    if (res.wasCached) {
        IX_LOG_INFO("ShaderTool", "Up-to-date (cached): '%s'", outputPath.string().c_str());
    }
    return 0;
}