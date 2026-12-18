#pragma once

#include "ixion/baker/TextureBaker.h"
#include "ixion/core/Types.h"
#include "ixion/engine/MeshletData.h"

#include <filesystem>
#include <string>

namespace ixion::tools {

struct SceneBakeOptions {
    BakeTargetProfile target          = BakeTargetProfile::DesktopX64_BC7;
    AstcBlockSize     colorAstcBlock  = AstcBlockSize::Block6x6;
    AstcBlockSize     normalAstcBlock = AstcBlockSize::Block4x4;
    u32               maxTextureDim   = 2048U;
    bool                packOrm              = true;
    bool                fastQuality          = true;
    bool                buildMeshletsAndLods = true;
    MeshOptimizeOptions meshOptimizeOptions{};
    std::string         embeddedSceneText{};
    std::string         embeddedProjectText{};
};

struct SceneBakeStats {
    u32   bakedMeshes        = 0U;
    u32   bakedTextures      = 0U;
    u32   packedOrmTextures  = 0U;
    usize sourceRawBytes     = 0U;
    usize bakedPakBytes      = 0U;
    f64   elapsedMs          = 0.0;
    u32   bakedMeshV2Count   = 0U;
    u32   totalBakedLods     = 0U;
    u32   totalBakedMeshlets = 0U;
};

bool BakeGltfSceneToPak(const std::filesystem::path& inputGltf,
                        const std::filesystem::path& outputPak,
                        const SceneBakeOptions& options,
                        SceneBakeStats* outStats = nullptr,
                        std::string* outError = nullptr) noexcept;

bool BakeBuiltinValidationSceneToPak(const std::filesystem::path& outputPak,
                                     const SceneBakeOptions& options,
                                     SceneBakeStats* outStats = nullptr,
                                     std::string* outError = nullptr) noexcept;

bool BakeImageFileToPak(const std::filesystem::path& inputImage,
                        const std::filesystem::path& outputPak,
                        const TextureBakeOptions& options,
                        std::string* outError = nullptr) noexcept;

bool InspectPakFile(const std::filesystem::path& pakPath,
                    std::string& outReport,
                    std::string* outError = nullptr) noexcept;

} // namespace ixion::tools
