#include "ixion/baker/AssetBaker.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace ixion;
using namespace ixion::tools;

namespace {

void PrintUsage() {
    std::printf(
        "IxionAssetBaker — Offline Asset Baker (BC7 / ASTC / ORM / Mipmaps / Meshlets / .pak)\n"
        "Usage:\n"
        "  IxionAssetBaker --input=<.gltf|.glb|.png|.jpg> --output=<out.pak>\n"
        "                  [--target=desktop-x64|embedded-arm64|quest2|raw]\n"
        "                  [--astc-block=4x4|6x6|8x8] [--max-dim=<N>] [--quality=fast|medium]\n"
        "                  [--no-meshlets] [--max-lods=1..4]\n"
        "                  [--embed-scene=<scene.ixscene>] [--embed-project=<project.ixproj>]\n"
        "  IxionAssetBaker --builtin-sphere --output=<out.pak>\n"
        "                  [--target=desktop-x64|embedded-arm64|quest2|raw]\n"
        "                  [--astc-block=4x4|6x6|8x8] [--max-dim=<N>] [--quality=fast|medium]\n"
        "  IxionAssetBaker --inspect=<in.pak>\n");
}

bool ReadTextFileAll(const std::filesystem::path& path, std::string& outText) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    std::ostringstream oss{};
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        return false;
    }
    outText = oss.str();
    return true;
}

std::string ToLowerCopy(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

} // namespace

int main(int argc, char** argv) {
    if (argc <= 1) {
        PrintUsage();
        return 1;
    }

    std::string       inputPath{};
    std::string       outputPath{};
    std::string       inspectPath{};
    std::string       embedScenePath{};
    std::string       embedProjectPath{};
    BakeTargetProfile target      = BakeTargetProfile::DesktopX64_BC7;
    AstcBlockSize     astcBlock   = AstcBlockSize::Block6x6;
    bool              astcSet     = false;
    u32               maxDim               = 2048U;
    bool              fastQuality          = true;
    bool              buildMeshletsAndLods = true;
    u32               maxLods              = kMaxMeshLodLevels;
    bool              builtinSphere        = false;

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (arg == nullptr) {
            continue;
        }
        if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            PrintUsage();
            return 0;
        } else if (std::strncmp(arg, "--input=", 8) == 0) {
            inputPath = arg + 8;
        } else if (std::strncmp(arg, "--output=", 9) == 0) {
            outputPath = arg + 9;
        } else if (std::strncmp(arg, "--inspect=", 10) == 0) {
            inspectPath = arg + 10;
        } else if (std::strncmp(arg, "--embed-scene=", 14) == 0) {
            embedScenePath = arg + 14;
        } else if (std::strncmp(arg, "--embed-project=", 16) == 0) {
            embedProjectPath = arg + 16;
        } else if (std::strncmp(arg, "--target=", 9) == 0) {
            const std::string t = ToLowerCopy(arg + 9);
            if (t == "desktop-x64") {
                target = BakeTargetProfile::DesktopX64_BC7;
            } else if (t == "embedded-arm64" || t == "quest2") {
                target = BakeTargetProfile::EmbeddedArm64_ASTC;
            } else if (t == "raw") {
                target = BakeTargetProfile::RawRgba8;
            } else {
                std::fprintf(stderr, "Error: unknown --target='%s'\n", arg + 9);
                return 1;
            }
        } else if (std::strncmp(arg, "--astc-block=", 13) == 0) {
            const std::string b = ToLowerCopy(arg + 13);
            astcSet = true;
            if (b == "4x4") {
                astcBlock = AstcBlockSize::Block4x4;
            } else if (b == "6x6") {
                astcBlock = AstcBlockSize::Block6x6;
            } else if (b == "8x8") {
                astcBlock = AstcBlockSize::Block8x8;
            } else {
                std::fprintf(stderr, "Error: unknown --astc-block='%s'\n", arg + 13);
                return 1;
            }
        } else if (std::strncmp(arg, "--max-dim=", 10) == 0) {
            const long long val = std::strtoll(arg + 10, nullptr, 10);
            if (val > 0LL && val <= 16384LL) {
                maxDim = static_cast<u32>(val);
            } else {
                std::fprintf(stderr, "Error: invalid --max-dim='%s'\n", arg + 10);
                return 1;
            }
        } else if (std::strncmp(arg, "--quality=", 10) == 0) {
            const std::string q = ToLowerCopy(arg + 10);
            if (q == "fast") {
                fastQuality = true;
            } else if (q == "medium") {
                fastQuality = false;
            } else {
                std::fprintf(stderr, "Error: unknown --quality='%s'\n", arg + 10);
                return 1;
            }
        } else if (std::strcmp(arg, "--builtin-sphere") == 0) {
            builtinSphere = true;
        } else if (std::strcmp(arg, "--no-meshlets") == 0) {
            buildMeshletsAndLods = false;
        } else if (std::strncmp(arg, "--max-lods=", 11) == 0) {
            char* endPtr = nullptr;
            const long long val = std::strtoll(arg + 11, &endPtr, 10);
            if (endPtr != (arg + 11) && *endPtr == '\0' &&
                val >= 1LL && val <= static_cast<long long>(kMaxMeshLodLevels)) {
                maxLods = static_cast<u32>(val);
            } else {
                std::fprintf(stderr, "Error: invalid --max-lods='%s' (expected 1..%u)\n",
                             arg + 11, kMaxMeshLodLevels);
                return 1;
            }
        } else {
            std::fprintf(stderr, "Error: unrecognized argument '%s'\n", arg);
            PrintUsage();
            return 1;
        }
    }

    if (!inspectPath.empty()) {
        std::string report{};
        std::string err{};
        if (!InspectPakFile(inspectPath, report, &err)) {
            std::fprintf(stderr, "Inspect failed: %s\n", err.c_str());
            return 1;
        }
        std::printf("%s", report.c_str());
        return 0;
    }

    if (builtinSphere) {
        if (outputPath.empty()) {
            std::fprintf(stderr, "Error: --output is required with --builtin-sphere.\n");
            PrintUsage();
            return 1;
        }
        SceneBakeOptions opts{};
        opts.target                          = target;
        opts.colorAstcBlock                  = astcSet ? astcBlock : AstcBlockSize::Block6x6;
        opts.normalAstcBlock                 = AstcBlockSize::Block4x4;
        opts.maxTextureDim                   = maxDim;
        opts.packOrm                         = true;
        opts.fastQuality                     = fastQuality;
        opts.buildMeshletsAndLods            = buildMeshletsAndLods;
        opts.meshOptimizeOptions.maxLodCount = maxLods;

        SceneBakeStats stats{};
        std::string    err{};
        if (!BakeBuiltinValidationSceneToPak(outputPath, opts, &stats, &err)) {
            std::fprintf(stderr, "Builtin sphere bake failed: %s\n", err.c_str());
            return 1;
        }

        std::printf("Baked builtin-sphere -> '%s' | target=%s | meshes=%u (v2=%u, lods=%u, meshlets=%u) | textures=%u | raw=%zu B -> pak=%zu B | %.2f ms\n",
                    outputPath.c_str(),
                    ToString(opts.target),
                    stats.bakedMeshes,
                    stats.bakedMeshV2Count,
                    stats.totalBakedLods,
                    stats.totalBakedMeshlets,
                    stats.bakedTextures,
                    stats.sourceRawBytes,
                    stats.bakedPakBytes,
                    stats.elapsedMs);
        return 0;
    }

    if (inputPath.empty() || outputPath.empty()) {
        std::fprintf(stderr, "Error: --input and --output are required unless --inspect is specified.\n");
        PrintUsage();
        return 1;
    }

    const std::filesystem::path inFile(inputPath);
    const std::string ext = ToLowerCopy(inFile.extension().string());
    std::string err{};

    if (ext == ".gltf" || ext == ".glb") {
        SceneBakeOptions opts{};
        opts.target                          = target;
        opts.colorAstcBlock                  = astcSet ? astcBlock : AstcBlockSize::Block6x6;
        opts.normalAstcBlock                 = AstcBlockSize::Block4x4;
        opts.maxTextureDim                   = maxDim;
        opts.packOrm                         = true;
        opts.fastQuality                     = fastQuality;
        opts.buildMeshletsAndLods            = buildMeshletsAndLods;
        opts.meshOptimizeOptions.maxLodCount = maxLods;

        if (!embedScenePath.empty() && !ReadTextFileAll(embedScenePath, opts.embeddedSceneText)) {
            std::fprintf(stderr, "Error: failed to read --embed-scene file '%s'\n", embedScenePath.c_str());
            return 1;
        }
        if (!embedProjectPath.empty() && !ReadTextFileAll(embedProjectPath, opts.embeddedProjectText)) {
            std::fprintf(stderr, "Error: failed to read --embed-project file '%s'\n", embedProjectPath.c_str());
            return 1;
        }

        SceneBakeStats stats{};
        if (!BakeGltfSceneToPak(inFile, outputPath, opts, &stats, &err)) {
            std::fprintf(stderr, "Bake failed: %s\n", err.c_str());
            return 1;
        }

        std::printf("Baked glTF -> '%s' | target=%s | meshes=%u (v2=%u, lods=%u, meshlets=%u) | textures=%u (ORM=%u) | raw=%zu B -> pak=%zu B | %.2f ms\n",
                    outputPath.c_str(),
                    ToString(opts.target),
                    stats.bakedMeshes,
                    stats.bakedMeshV2Count,
                    stats.totalBakedLods,
                    stats.totalBakedMeshlets,
                    stats.bakedTextures,
                    stats.packedOrmTextures,
                    stats.sourceRawBytes,
                    stats.bakedPakBytes,
                    stats.elapsedMs);
        return 0;
    }

    TextureBakeOptions texOpts{};
    texOpts.target          = target;
    texOpts.astcBlock       = astcSet ? astcBlock : AstcBlockSize::Block4x4;
    texOpts.semantic        = TextureSemantic::BaseColorSrgb;
    texOpts.maxDimension    = maxDim;
    texOpts.generateMipmaps = true;
    texOpts.fastQuality     = fastQuality;

    if (!BakeImageFileToPak(inFile, outputPath, texOpts, &err)) {
        std::fprintf(stderr, "Bake image failed: %s\n", err.c_str());
        return 1;
    }

    std::printf("Baked image -> '%s' | target=%s | maxDim=%u\n",
                outputPath.c_str(),
                ToString(texOpts.target),
                texOpts.maxDimension);
    return 0;
}
