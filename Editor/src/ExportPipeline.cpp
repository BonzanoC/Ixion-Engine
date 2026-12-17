#include "ixion/editor/ExportPipeline.h"

#include "ixion/engine/PakArchive.h"
#include "ixion/platform/Process.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace ixion {
namespace {

u32 TierNumber(TierLevel tier) noexcept {
    switch (tier) {
        case TierLevel::Tier0: return 0U;
        case TierLevel::Tier1: return 1U;
        case TierLevel::Tier2: return 2U;
    }
    return 1U;
}

u32 DefaultCpuBudgetMbForTier(TierLevel tier) noexcept {
    switch (tier) {
        case TierLevel::Tier0: return 64U;
        case TierLevel::Tier1: return 512U;
        case TierLevel::Tier2: return 2048U;
    }
    return 512U;
}

bool WriteTextFile(const std::filesystem::path& path, const std::string& content) noexcept {
    try {
        if (path.has_parent_path()) {
            std::error_code ec{};
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        return ofs.good();
    } catch (...) {
        return false;
    }
}

bool ReadTextFile(const std::filesystem::path& path, std::string& outText) noexcept {
    try {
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
    } catch (...) {
        return false;
    }
}

bool DirectoryHasSpvFiles(const std::filesystem::path& dir) noexcept {
    try {
        std::error_code ec{};
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
            return false;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".spv") {
                return true;
            }
        }
        return false;
    } catch (...) {
        return false;
    }
}

std::string BuildDockerCommandString(const std::filesystem::path& repoRoot,
                                     const std::vector<std::string>& cmakeFlags) {
    const std::string mountSrc = repoRoot.empty() ? std::string(".") : repoRoot.string();
    std::ostringstream oss{};
    oss << "docker run --rm -v \"" << mountSrc << ":/src\" -w /src ixion/arm64-toolchain:0.1 sh -c \""
        << "cmake -G Ninja -S /src -B /src/build-arm64 -DCMAKE_BUILD_TYPE=Release";
    for (const std::string& flag : cmakeFlags) {
        oss << ' ' << flag;
    }
    oss << " && cmake --build /src/build-arm64 --target IxionRuntime\"";
    return oss.str();
}

std::string FormatModulesList(ProjectModuleFlags flags) {
    constexpr std::array<ProjectModuleFlags, 8> kAll{{
        ProjectModuleFlags::Core,
        ProjectModuleFlags::Render3D,
        ProjectModuleFlags::CsmShadows,
        ProjectModuleFlags::BloomHdr,
        ProjectModuleFlags::IblEnvironment,
        ProjectModuleFlags::Telemetry,
        ProjectModuleFlags::EditorImPlot,
        ProjectModuleFlags::EditorImGuizmo
    }};
    std::string out{};
    for (const ProjectModuleFlags f : kAll) {
        if (HasFlag(flags, f)) {
            if (!out.empty()) out += ",";
            out += ToString(f);
        }
    }
    return out;
}

} // namespace

const char* ToString(ExportTargetPlatform target) noexcept {
    switch (target) {
        case ExportTargetPlatform::WindowsX64:       return "WindowsX64";
        case ExportTargetPlatform::LinuxX64:         return "LinuxX64";
        case ExportTargetPlatform::EmbeddedLinuxArm64: return "EmbeddedLinuxArm64";
    }
    return "Unknown";
}

const char* ToString(ExportRequirementStatus status) noexcept {
    switch (status) {
        case ExportRequirementStatus::Ready:                  return "Ready";
        case ExportRequirementStatus::InvalidConfig:          return "InvalidConfig";
        case ExportRequirementStatus::MissingRuntimeBinary:   return "MissingRuntimeBinary";
        case ExportRequirementStatus::MissingAssetBaker:      return "MissingAssetBaker";
        case ExportRequirementStatus::MissingShaders:         return "MissingShaders";
        case ExportRequirementStatus::DockerNotFound:         return "DockerNotFound";
        case ExportRequirementStatus::DockerDaemonNotRunning: return "DockerDaemonNotRunning";
        case ExportRequirementStatus::BakeFailed:             return "BakeFailed";
        case ExportRequirementStatus::IoError:                return "IoError";
    }
    return "Unknown";
}

bool TargetRequiresDocker(ExportTargetPlatform target) noexcept {
    return target == ExportTargetPlatform::EmbeddedLinuxArm64;
}

std::vector<std::string> BuildCMakeFlagsForExport(const ProjectManifest& project,
                                                  const ExportConfig& config) noexcept {
    std::vector<std::string> flags{};
    try {
        flags.push_back("-DIXION_BUILD_EDITOR=OFF");
        flags.push_back("-DIXION_BUILD_ASSET_BAKER=OFF");
        flags.push_back("-DIXION_BUILD_TESTS=OFF");
        flags.push_back("-DIXION_ENABLE_SHADER_COMPILER=OFF");

        const bool render3d = HasFlag(project.enabledModules, ProjectModuleFlags::Render3D);
        const bool headlessTarget =
            !render3d ||
            project.templateType == ProjectTemplate::HeadlessSimulation ||
            (config.target == ExportTargetPlatform::EmbeddedLinuxArm64 && config.targetTier == TierLevel::Tier0);

        if (headlessTarget) {
            flags.push_back("-DIXION_HEADLESS_ONLY=ON");
            flags.push_back("-DIXION_ENABLE_VULKAN=OFF");
        } else {
            flags.push_back("-DIXION_HEADLESS_ONLY=OFF");
            flags.push_back("-DIXION_ENABLE_VULKAN=ON");
        }

        if (config.target == ExportTargetPlatform::EmbeddedLinuxArm64) {
            flags.push_back("-DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-linux-gnu.cmake");
        }
    } catch (...) {
    }
    return flags;
}

ExportPreflightReport RunExportPreflight(const ProjectManifest& project,
                                         const ExportConfig& config,
                                         bool probeDocker) noexcept {
    ExportPreflightReport report{};
    try {
        report.requiresDocker = TargetRequiresDocker(config.target);
        report.cmakeFlags     = BuildCMakeFlagsForExport(project, config);

        if (config.outputDirectory.empty()) {
            report.status  = ExportRequirementStatus::InvalidConfig;
            report.summary = "Output directory path is empty.";
            return report;
        }

        const bool render3d = HasFlag(project.enabledModules, ProjectModuleFlags::Render3D);

        if (config.target == ExportTargetPlatform::WindowsX64) {
            std::error_code ec{};
            if (config.runtimeBinaryPath.empty() || !std::filesystem::is_regular_file(config.runtimeBinaryPath, ec)) {
                report.status          = ExportRequirementStatus::MissingRuntimeBinary;
                report.summary         = "IxionRuntime.exe was not found at configured runtimeBinaryPath.";
                report.remediationHint = "Build the IxionRuntime target first before exporting Windows x64.";
                return report;
            }
            if (render3d && !DirectoryHasSpvFiles(config.shaderDirectory)) {
                report.status          = ExportRequirementStatus::MissingShaders;
                report.summary         = "Compiled Forward+ SPIR-V shaders (.spv) were not found in shaderDirectory.";
                report.remediationHint = "Build IxionRenderShaders or disable Render3D in project.ixproj.";
                return report;
            }
            report.status  = ExportRequirementStatus::Ready;
            report.summary = "Windows x64 native export ready (zero external dependencies — ADR-010).";
            return report;
        }

        if (config.target == ExportTargetPlatform::LinuxX64) {
            report.status  = ExportRequirementStatus::Ready;
            report.summary = "Linux x64 export package ready (zero Docker required — ADR-010).";
            return report;
        }

        // EmbeddedLinuxArm64 (ADR-010: Docker required ONLY on demand for ARM64 cross-compile)
        report.dockerCommandPreview = BuildDockerCommandString(config.repoRootDirectory, report.cmakeFlags);

        if (probeDocker) {
            report.dockerChecked = true;
            i32 exitCode = -1;
            const std::array<std::string, 1> dockerArgs{"info"};
            const bool launched = RunProcessAndWait("docker", dockerArgs, exitCode, {}, 5000U);
            if (!launched) {
                report.status          = ExportRequirementStatus::DockerNotFound;
                report.dockerAvailable = false;
                report.summary         = "Docker CLI was not found in PATH (required only for Embedded ARM64 cross-compile).";
                report.remediationHint = "Install Docker Desktop (or build the ARM64 binary on a Linux host). Native Win/Linux export works without Docker (ADR-010).";
                return report;
            }
            if (exitCode != 0) {
                report.status          = ExportRequirementStatus::DockerDaemonNotRunning;
                report.dockerAvailable = false;
                report.summary         = "Docker CLI is installed, but the Docker daemon is not running.";
                report.remediationHint = "Start Docker Desktop and retry, or export the ARM64 asset package + build-arm64-docker.bat without invoking Docker now.";
                return report;
            }
            report.dockerAvailable = true;
            report.status          = ExportRequirementStatus::Ready;
            report.summary         = "Docker daemon is active and ready for Embedded Linux ARM64 cross-compile.";
            return report;
        }

        report.status  = ExportRequirementStatus::Ready;
        report.summary = "Embedded Linux ARM64 package ready (ASTC + run.sh + on-demand build-arm64-docker.bat).";
        return report;
    } catch (const std::exception& ex) {
        report.status  = ExportRequirementStatus::IoError;
        report.summary = ex.what();
        return report;
    } catch (...) {
        report.status  = ExportRequirementStatus::IoError;
        report.summary = "Unexpected exception during export preflight.";
        return report;
    }
}

ExportResult ExportProject(const ProjectManifest& project,
                           const Scene& scene,
                           const SceneSerializationMetadata& sceneMeta,
                           const ExportConfig& config) noexcept {
    ExportResult result{};
    try {
        // Step 1: Preflight (probe Docker ONLY if EmbeddedLinuxArm64 AND invokeDockerBuild == true)
        const bool shouldProbeDocker =
            (config.target == ExportTargetPlatform::EmbeddedLinuxArm64) && config.invokeDockerBuild;
        const ExportPreflightReport preflight = RunExportPreflight(project, config, shouldProbeDocker);
        if (preflight.status != ExportRequirementStatus::Ready) {
            result.success = false;
            result.status  = preflight.status;
            result.message = preflight.summary;
            return result;
        }

        std::error_code ec{};
        std::filesystem::create_directories(config.outputDirectory, ec);
        if (ec) {
            result.status  = ExportRequirementStatus::IoError;
            result.message = "Failed to create export output directory: " + config.outputDirectory.string();
            return result;
        }

        result.outputDirectory = config.outputDirectory;

        // Step 2: Write ixion.cfg, scene.ixscene, and project.ixproj
        result.configPath = config.outputDirectory / "ixion.cfg";
        {
            std::ostringstream cfg{};
            cfg << "# Auto-generated by Ixion ExportPipeline\n";
            cfg << "tier=" << TierNumber(config.targetTier) << '\n';
            cfg << "cpu_budget_mb=" << DefaultCpuBudgetMbForTier(config.targetTier) << '\n';
            if (!WriteTextFile(result.configPath, cfg.str())) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to write ixion.cfg.";
                return result;
            }
        }

        const std::filesystem::path sceneFilePath = config.outputDirectory / "scene.ixscene";
        std::string ioErr{};
        if (!SaveSceneToFile(sceneFilePath, scene, &sceneMeta, &ioErr)) {
            result.status  = ExportRequirementStatus::IoError;
            result.message = "Failed to serialize scene.ixscene: " + ioErr;
            return result;
        }

        const std::filesystem::path projFilePath = config.outputDirectory / "project.ixproj";
        if (!SaveProjectManifest(projFilePath, project, &ioErr)) {
            result.status  = ExportRequirementStatus::IoError;
            result.message = "Failed to write project.ixproj: " + ioErr;
            return result;
        }

        // Step 3: Build assets.pak (invoke IxionAssetBaker.exe when Render3D + sourceGltf; else PakWriter directly)
        result.pakPath = config.outputDirectory / "assets.pak";
        const bool render3dEnabled = HasFlag(project.enabledModules, ProjectModuleFlags::Render3D);
        const bool hasSourceGltf   = !sceneMeta.sourceGltf.empty() &&
                                     std::filesystem::is_regular_file(sceneMeta.sourceGltf, ec);
        const bool hasBakerExe     = !config.assetBakerPath.empty() &&
                                     std::filesystem::is_regular_file(config.assetBakerPath, ec);

        if (render3dEnabled && hasSourceGltf) {
            if (!hasBakerExe) {
                result.status  = ExportRequirementStatus::MissingAssetBaker;
                result.message = "IxionAssetBaker executable is required to bake sourceGltf assets.";
                return result;
            }

            std::string bakerTarget = "desktop-x64";
            if (config.target == ExportTargetPlatform::EmbeddedLinuxArm64) {
                bakerTarget = "embedded-arm64";
            }

            const std::vector<std::string> bakerArgs{
                "--input=" + sceneMeta.sourceGltf,
                "--output=" + result.pakPath.string(),
                "--target=" + bakerTarget,
                "--astc-block=" + (config.astcBlockSize.empty() ? std::string("6x6") : config.astcBlockSize),
                "--max-dim=" + std::to_string(std::max(config.maxTextureDim, 64U)),
                "--quality=" + std::string(config.fastTextureCompression ? "fast" : "medium"),
                "--embed-scene=" + sceneFilePath.string(),
                "--embed-project=" + projFilePath.string()
            };

            i32 bakerExit = -1;
            if (!RunProcessAndWait(config.assetBakerPath, bakerArgs, bakerExit, {}, 120000U) || bakerExit != 0) {
                result.status  = ExportRequirementStatus::BakeFailed;
                result.message = "IxionAssetBaker failed while baking '" + sceneMeta.sourceGltf +
                                 "' (exitCode=" + std::to_string(bakerExit) + ").";
                return result;
            }
        } else {
            // Procedural scene (pbr5x5) or Minimal2D/HeadlessSimulation without external glTF
            std::string sceneText{};
            std::string projText{};
            if (!ReadTextFile(sceneFilePath, sceneText) || !ReadTextFile(projFilePath, projText)) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to read serialized scene/project for direct .pak packaging.";
                return result;
            }

            std::ostringstream miniManifest{};
            miniManifest << "ixbake_version=1\n";
            miniManifest << "source=procedural\n";
            miniManifest << "target=" << ToString(config.target) << '\n';
            miniManifest << "mesh_count=0\n";
            miniManifest << "material_count=0\n";
            miniManifest << "embedded_scene=scene/main.ixscene\n";
            miniManifest << "embedded_project=project.ixproj\n";
            const std::string miniStr = miniManifest.str();

            PakWriter writer{};
            (void)writer.AddEntry("scene/main.ixscene",
                                  IxPakAssetType::Scene,
                                  std::span<const u8>(reinterpret_cast<const u8*>(sceneText.data()), sceneText.size()));
            (void)writer.AddEntry("project.ixproj",
                                  IxPakAssetType::Manifest,
                                  std::span<const u8>(reinterpret_cast<const u8*>(projText.data()), projText.size()));
            (void)writer.AddEntry("manifest.ixbake",
                                  IxPakAssetType::Manifest,
                                  std::span<const u8>(reinterpret_cast<const u8*>(miniStr.data()), miniStr.size()));

            if (!writer.WriteToFile(result.pakPath, &ioErr)) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to write assets.pak: " + ioErr;
                return result;
            }
        }

        // Step 4: Platform-specific runtime binary, modular shader trimming, and launch scripts
        if (config.target == ExportTargetPlatform::WindowsX64) {
            result.runtimeExecutablePath = config.outputDirectory / "IxionRuntime.exe";
            std::filesystem::copy_file(config.runtimeBinaryPath,
                                       result.runtimeExecutablePath,
                                       std::filesystem::copy_options::overwrite_existing,
                                       ec);
            if (ec) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to copy IxionRuntime.exe to export directory.";
                return result;
            }

            if (render3dEnabled) {
                const std::filesystem::path dstShaderDir = config.outputDirectory / "shaders";
                std::filesystem::create_directories(dstShaderDir, ec);
                if (ec) {
                    result.status  = ExportRequirementStatus::IoError;
                    result.message = "Failed to create shaders/ directory in export output.";
                    return result;
                }
                for (const auto& entry : std::filesystem::directory_iterator(config.shaderDirectory, ec)) {
                    if (entry.is_regular_file(ec) && entry.path().extension() == ".spv") {
                        std::filesystem::copy_file(entry.path(),
                                                   dstShaderDir / entry.path().filename(),
                                                   std::filesystem::copy_options::overwrite_existing,
                                                   ec);
                        if (ec) {
                            result.status  = ExportRequirementStatus::IoError;
                            result.message = "Failed copying shader: " + entry.path().filename().string();
                            return result;
                        }
                        ++result.copiedShaderCount;
                    }
                }
            }

            const std::filesystem::path runBat = config.outputDirectory / "run.bat";
            if (!WriteTextFile(runBat, "@echo off\r\n\"%~dp0IxionRuntime.exe\" %*\r\n")) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to write run.bat.";
                return result;
            }
        } else if (config.target == ExportTargetPlatform::EmbeddedLinuxArm64) {
            const std::filesystem::path runSh = config.outputDirectory / "run.sh";
            const std::string runShBody =
                "#!/usr/bin/env sh\n"
                "DIR=\"$(cd \"$(dirname \"$0\")\" && pwd)\"\n"
                "exec \"$DIR/IxionRuntime\" --config=\"$DIR/ixion.cfg\" --pak=\"$DIR/assets.pak\" \"$@\"\n";
            if (!WriteTextFile(runSh, runShBody)) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to write run.sh.";
                return result;
            }

            const std::filesystem::path dockerBat = config.outputDirectory / "build-arm64-docker.bat";
            std::ostringstream dockerScript{};
            dockerScript << "@echo off\r\n";
            dockerScript << "REM On-demand ARM64 cross-compile script (ADR-010)\r\n";
            dockerScript << preflight.dockerCommandPreview << "\r\n";
            dockerScript << "if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%\r\n";
            dockerScript << "copy /Y \"" << (config.repoRootDirectory / "build-arm64" / "Runtime" / "IxionRuntime").string()
                         << "\" \"%~dp0IxionRuntime\"\r\n";
            if (!WriteTextFile(dockerBat, dockerScript.str())) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to write build-arm64-docker.bat.";
                return result;
            }

            if (config.invokeDockerBuild) {
                const std::string mountSrc = config.repoRootDirectory.empty()
                                                 ? std::string(".")
                                                 : config.repoRootDirectory.string();
                std::ostringstream shellCmd{};
                shellCmd << "cmake -G Ninja -S /src -B /src/build-arm64 -DCMAKE_BUILD_TYPE=Release";
                for (const std::string& f : preflight.cmakeFlags) {
                    shellCmd << ' ' << f;
                }
                shellCmd << " && cmake --build /src/build-arm64 --target IxionRuntime";

                const std::vector<std::string> dockerArgs{
                    "run", "--rm", "-v", mountSrc + ":/src", "-w", "/src",
                    "ixion/arm64-toolchain:0.1", "sh", "-c", shellCmd.str()
                };
                i32 dockerExit = -1;
                if (!RunProcessAndWait("docker", dockerArgs, dockerExit, {}, 600000U) || dockerExit != 0) {
                    result.status  = ExportRequirementStatus::BakeFailed;
                    result.message = "Docker ARM64 cross-compile failed (exitCode=" + std::to_string(dockerExit) + ").";
                    return result;
                }

                const std::filesystem::path builtBin = config.repoRootDirectory / "build-arm64" / "Runtime" / "IxionRuntime";
                if (std::filesystem::is_regular_file(builtBin, ec)) {
                    result.runtimeExecutablePath = config.outputDirectory / "IxionRuntime";
                    std::filesystem::copy_file(builtBin,
                                               result.runtimeExecutablePath,
                                               std::filesystem::copy_options::overwrite_existing,
                                               ec);
                }
            }
        } else {
            // LinuxX64 package (data + run.sh, zero Docker)
            const std::filesystem::path runSh = config.outputDirectory / "run.sh";
            const std::string runShBody =
                "#!/usr/bin/env sh\n"
                "DIR=\"$(cd \"$(dirname \"$0\")\" && pwd)\"\n"
                "exec \"$DIR/IxionRuntime\" --config=\"$DIR/ixion.cfg\" --pak=\"$DIR/assets.pak\" \"$@\"\n";
            if (!WriteTextFile(runSh, runShBody)) {
                result.status  = ExportRequirementStatus::IoError;
                result.message = "Failed to write run.sh.";
                return result;
            }
        }

        // Step 5: Inventory exported files & write export-manifest.ixexp
        result.manifestPath = config.outputDirectory / "export-manifest.ixexp";
        result.generatedFiles.clear();
        result.totalExportedBytes = 0U;

        for (const auto& entry : std::filesystem::recursive_directory_iterator(config.outputDirectory, ec)) {
            if (entry.is_regular_file(ec)) {
                if (entry.path() == result.manifestPath) {
                    continue;
                }
                const auto rel = std::filesystem::relative(entry.path(), config.outputDirectory, ec);
                result.generatedFiles.push_back(rel.generic_string());
                const auto sz = entry.file_size(ec);
                if (!ec) {
                    result.totalExportedBytes += static_cast<usize>(sz);
                }
            }
        }
        std::sort(result.generatedFiles.begin(), result.generatedFiles.end());

        std::ostringstream expManifest{};
        expManifest << "ixexport_version=1\n";
        expManifest << "project=" << project.name << '\n';
        expManifest << "target=" << ToString(config.target) << '\n';
        expManifest << "tier=" << TierNumber(config.targetTier) << '\n';
        expManifest << "modules=" << FormatModulesList(project.enabledModules) << '\n';
        expManifest << "requires_docker=" << (TargetRequiresDocker(config.target) ? 1 : 0) << '\n';
        expManifest << "shader_count=" << result.copiedShaderCount << '\n';
        expManifest << "file_count=" << (result.generatedFiles.size() + 1U) << '\n';
        expManifest << "total_bytes=" << result.totalExportedBytes << '\n';
        for (usize i = 0U; i < result.generatedFiles.size(); ++i) {
            expManifest << "file." << i << '=' << result.generatedFiles[i] << '\n';
        }
        const std::string expManifestStr = expManifest.str();
        if (!WriteTextFile(result.manifestPath, expManifestStr)) {
            result.status  = ExportRequirementStatus::IoError;
            result.message = "Failed to write export-manifest.ixexp.";
            return result;
        }
        result.generatedFiles.push_back("export-manifest.ixexp");
        result.totalExportedBytes += expManifestStr.size();

        result.success = true;
        result.status  = ExportRequirementStatus::Ready;
        result.message = std::string("Export succeeded (") + ToString(config.target) + ", " +
                         std::to_string(result.generatedFiles.size()) + " files).";
        return result;
    } catch (const std::exception& ex) {
        result.success = false;
        result.status  = ExportRequirementStatus::IoError;
        result.message = ex.what();
        return result;
    } catch (...) {
        result.success = false;
        result.status  = ExportRequirementStatus::IoError;
        result.message = "Unexpected exception during ExportProject.";
        return result;
    }
}

} // namespace ixion
