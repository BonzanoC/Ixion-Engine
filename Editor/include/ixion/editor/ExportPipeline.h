#pragma once

#include "ixion/core/Capabilities.h"
#include "ixion/core/Types.h"
#include "ixion/editor/ProjectManifest.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/SceneSerializer.h"

#include <filesystem>
#include <string>
#include <vector>

namespace ixion {

enum class ExportTargetPlatform : u8 {
    WindowsX64 = 0,
    LinuxX64,
    EmbeddedLinuxArm64
};

enum class ExportRequirementStatus : u8 {
    Ready = 0,
    InvalidConfig,
    MissingRuntimeBinary,
    MissingAssetBaker,
    MissingShaders,
    DockerNotFound,
    DockerDaemonNotRunning,
    BakeFailed,
    IoError
};

struct ExportConfig {
    ExportTargetPlatform  target                 = ExportTargetPlatform::WindowsX64;
    TierLevel             targetTier             = TierLevel::Tier2;
    std::filesystem::path outputDirectory{};
    std::filesystem::path runtimeBinaryPath{};
    std::filesystem::path assetBakerPath{};
    std::filesystem::path shaderDirectory{};
    std::filesystem::path repoRootDirectory{};
    std::string           astcBlockSize{"6x6"};
    u32                   maxTextureDim          = 2048U;
    bool                  fastTextureCompression = true;
    bool                  invokeDockerBuild      = false; // ADR-010: opt-in, EmbeddedLinuxArm64 only
};

struct ExportPreflightReport {
    ExportRequirementStatus  status         = ExportRequirementStatus::Ready;
    bool                     requiresDocker = false;
    bool                     dockerChecked  = false;
    bool                     dockerAvailable = false;
    std::string              summary{};
    std::string              remediationHint{};
    std::string              dockerCommandPreview{};
    std::vector<std::string> cmakeFlags{};
};

struct ExportResult {
    bool                     success            = false;
    ExportRequirementStatus  status             = ExportRequirementStatus::Ready;
    std::filesystem::path    outputDirectory{};
    std::filesystem::path    pakPath{};
    std::filesystem::path    configPath{};
    std::filesystem::path    manifestPath{};
    std::filesystem::path    runtimeExecutablePath{};
    u32                      copiedShaderCount  = 0U;
    usize                    totalExportedBytes = 0U;
    std::vector<std::string> generatedFiles{};
    std::string              message{};
};

const char* ToString(ExportTargetPlatform target) noexcept;
const char* ToString(ExportRequirementStatus status) noexcept;
bool        TargetRequiresDocker(ExportTargetPlatform target) noexcept;

std::vector<std::string> BuildCMakeFlagsForExport(const ProjectManifest& project,
                                                  const ExportConfig& config) noexcept;

ExportPreflightReport RunExportPreflight(const ProjectManifest& project,
                                         const ExportConfig& config,
                                         bool probeDocker = false) noexcept;

ExportResult ExportProject(const ProjectManifest& project,
                           const Scene& scene,
                           const SceneSerializationMetadata& sceneMeta,
                           const ExportConfig& config) noexcept;

} // namespace ixion
