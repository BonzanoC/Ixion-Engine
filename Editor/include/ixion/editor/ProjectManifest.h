#pragma once

#include "ixion/core/Capabilities.h"
#include "ixion/core/Types.h"

#include <filesystem>
#include <string>
#include <vector>

namespace ixion {

enum class ProjectTemplate : u8 {
    Minimal2D = 0,
    Industrial3D,
    TelemetryTwin,
    HeadlessSimulation
};

enum class ProjectModuleFlags : u32 {
    None           = 0U,
    Core           = 1U << 0,
    Render3D       = 1U << 1,
    CsmShadows     = 1U << 2,
    BloomHdr       = 1U << 3,
    IblEnvironment = 1U << 4,
    Telemetry      = 1U << 5,
    EditorImPlot   = 1U << 6,
    EditorImGuizmo = 1U << 7
};

constexpr ProjectModuleFlags operator|(ProjectModuleFlags a, ProjectModuleFlags b) noexcept {
    return static_cast<ProjectModuleFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

constexpr ProjectModuleFlags operator&(ProjectModuleFlags a, ProjectModuleFlags b) noexcept {
    return static_cast<ProjectModuleFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr bool HasFlag(ProjectModuleFlags mask, ProjectModuleFlags flag) noexcept {
    return (static_cast<u32>(mask) & static_cast<u32>(flag)) != 0U;
}

struct ProjectManifest {
    u32                   formatVersion  = 1U;
    std::string           name{"UntitledIxionProject"};
    std::filesystem::path rootDirectory{};
    ProjectTemplate       templateType   = ProjectTemplate::Industrial3D;
    TierLevel             targetTier     = TierLevel::Tier2;
    ProjectModuleFlags    enabledModules = ProjectModuleFlags::Core | ProjectModuleFlags::Render3D;
    std::string           defaultScene{"scenes/main.ixscene"};
    std::vector<std::string> sceneFiles{};
};

const char*        ToString(ProjectTemplate tpl) noexcept;
const char*        ToString(ProjectModuleFlags singleModule) noexcept;
ProjectModuleFlags GetDefaultModulesForTemplate(ProjectTemplate tpl) noexcept;

ProjectManifest MakeDefaultProjectManifest(const std::string& name,
                                           const std::filesystem::path& rootDir,
                                           ProjectTemplate tpl) noexcept;

bool SaveProjectManifest(const std::filesystem::path& ixprojPath,
                         const ProjectManifest& manifest,
                         std::string* outError = nullptr) noexcept;

bool LoadProjectManifest(const std::filesystem::path& ixprojPath,
                         ProjectManifest& outManifest,
                         std::string* outError = nullptr) noexcept;

bool CreateProjectOnDisk(const ProjectManifest& manifest,
                         std::filesystem::path* outManifestPath = nullptr,
                         std::string* outError = nullptr) noexcept;

} // namespace ixion
