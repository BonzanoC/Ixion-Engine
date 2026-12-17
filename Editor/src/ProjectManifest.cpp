#include "ixion/editor/ProjectManifest.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <string_view>

namespace ixion {
namespace {

constexpr std::array<ProjectModuleFlags, 8> kAllProjectModules{{
    ProjectModuleFlags::Core,
    ProjectModuleFlags::Render3D,
    ProjectModuleFlags::CsmShadows,
    ProjectModuleFlags::BloomHdr,
    ProjectModuleFlags::IblEnvironment,
    ProjectModuleFlags::Telemetry,
    ProjectModuleFlags::EditorImPlot,
    ProjectModuleFlags::EditorImGuizmo
}};

std::string Trim(std::string_view sv) {
    usize start = 0U;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])) != 0) {
        ++start;
    }
    usize end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1U])) != 0) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string SanitizeFilename(const std::string& rawName) {
    std::string out{};
    out.reserve(rawName.size());
    for (const char ch : rawName) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) != 0 || ch == '-' || ch == '_') {
            out.push_back(ch);
        } else if (std::isspace(uch) != 0) {
            out.push_back('_');
        }
    }
    if (out.empty()) {
        return "project";
    }
    return out;
}

bool ParseBoolValue(const std::string& val, bool& outBool) noexcept {
    if (val == "1" || val == "true" || val == "TRUE" || val == "True" || val == "on" || val == "ON") {
        outBool = true;
        return true;
    }
    if (val == "0" || val == "false" || val == "FALSE" || val == "False" || val == "off" || val == "OFF") {
        outBool = false;
        return true;
    }
    return false;
}

bool ParseProjectTemplate(const std::string& val, ProjectTemplate& outTpl) noexcept {
    if (val == "Minimal2D") {
        outTpl = ProjectTemplate::Minimal2D;
        return true;
    }
    if (val == "Industrial3D") {
        outTpl = ProjectTemplate::Industrial3D;
        return true;
    }
    if (val == "TelemetryTwin") {
        outTpl = ProjectTemplate::TelemetryTwin;
        return true;
    }
    if (val == "HeadlessSimulation") {
        outTpl = ProjectTemplate::HeadlessSimulation;
        return true;
    }
    return false;
}

bool ParseTierLevel(const std::string& val, TierLevel& outTier) noexcept {
    if (val == "Tier0" || val == "0") {
        outTier = TierLevel::Tier0;
        return true;
    }
    if (val == "Tier1" || val == "1") {
        outTier = TierLevel::Tier1;
        return true;
    }
    if (val == "Tier2" || val == "2") {
        outTier = TierLevel::Tier2;
        return true;
    }
    return false;
}

const char* TierLevelKeyString(TierLevel tier) noexcept {
    switch (tier) {
        case TierLevel::Tier0: return "Tier0";
        case TierLevel::Tier1: return "Tier1";
        case TierLevel::Tier2: return "Tier2";
    }
    return "Tier2";
}

ProjectModuleFlags ParseModuleFlagByName(const std::string& key) noexcept {
    for (const ProjectModuleFlags mod : kAllProjectModules) {
        if (key == ToString(mod)) {
            return mod;
        }
    }
    return ProjectModuleFlags::None;
}

void SetError(std::string* outError, const char* msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = msg;
        } catch (...) {
        }
    }
}

} // namespace

const char* ToString(ProjectTemplate tpl) noexcept {
    switch (tpl) {
        case ProjectTemplate::Minimal2D:          return "Minimal2D";
        case ProjectTemplate::Industrial3D:       return "Industrial3D";
        case ProjectTemplate::TelemetryTwin:      return "TelemetryTwin";
        case ProjectTemplate::HeadlessSimulation: return "HeadlessSimulation";
    }
    return "Industrial3D";
}

const char* ToString(ProjectModuleFlags singleModule) noexcept {
    switch (singleModule) {
        case ProjectModuleFlags::None:           return "None";
        case ProjectModuleFlags::Core:           return "Core";
        case ProjectModuleFlags::Render3D:       return "Render3D";
        case ProjectModuleFlags::CsmShadows:     return "CsmShadows";
        case ProjectModuleFlags::BloomHdr:       return "BloomHdr";
        case ProjectModuleFlags::IblEnvironment: return "IblEnvironment";
        case ProjectModuleFlags::Telemetry:      return "Telemetry";
        case ProjectModuleFlags::EditorImPlot:   return "EditorImPlot";
        case ProjectModuleFlags::EditorImGuizmo: return "EditorImGuizmo";
    }
    return "Unknown";
}

ProjectModuleFlags GetDefaultModulesForTemplate(ProjectTemplate tpl) noexcept {
    switch (tpl) {
        case ProjectTemplate::Minimal2D:
            return ProjectModuleFlags::Core;
        case ProjectTemplate::Industrial3D:
            return ProjectModuleFlags::Core |
                   ProjectModuleFlags::Render3D |
                   ProjectModuleFlags::CsmShadows |
                   ProjectModuleFlags::BloomHdr |
                   ProjectModuleFlags::IblEnvironment |
                   ProjectModuleFlags::EditorImGuizmo;
        case ProjectTemplate::TelemetryTwin:
            return ProjectModuleFlags::Core |
                   ProjectModuleFlags::Render3D |
                   ProjectModuleFlags::CsmShadows |
                   ProjectModuleFlags::BloomHdr |
                   ProjectModuleFlags::IblEnvironment |
                   ProjectModuleFlags::Telemetry |
                   ProjectModuleFlags::EditorImPlot |
                   ProjectModuleFlags::EditorImGuizmo;
        case ProjectTemplate::HeadlessSimulation:
            return ProjectModuleFlags::Core |
                   ProjectModuleFlags::Telemetry;
    }
    return ProjectModuleFlags::Core;
}

ProjectManifest MakeDefaultProjectManifest(const std::string& name,
                                           const std::filesystem::path& rootDir,
                                           ProjectTemplate tpl) noexcept {
    ProjectManifest manifest{};
    try {
        manifest.formatVersion  = 1U;
        manifest.name           = name.empty() ? "UntitledIxionProject" : name;
        manifest.rootDirectory  = rootDir;
        manifest.templateType   = tpl;
        manifest.targetTier     = (tpl == ProjectTemplate::Minimal2D) ? TierLevel::Tier0
                                : (tpl == ProjectTemplate::HeadlessSimulation) ? TierLevel::Tier1
                                                                               : TierLevel::Tier2;
        manifest.enabledModules = GetDefaultModulesForTemplate(tpl) | ProjectModuleFlags::Core;
        manifest.defaultScene   = "scenes/main.ixscene";
        manifest.sceneFiles     = {manifest.defaultScene};
    } catch (...) {
    }
    return manifest;
}

bool SaveProjectManifest(const std::filesystem::path& ixprojPath,
                         const ProjectManifest& manifest,
                         std::string* outError) noexcept {
    if (outError != nullptr) {
        outError->clear();
    }
    if (ixprojPath.empty() || manifest.name.empty()) {
        SetError(outError, "Invalid manifest path or empty project name.");
        return false;
    }

    try {
        if (ixprojPath.has_parent_path()) {
            std::error_code ec{};
            std::filesystem::create_directories(ixprojPath.parent_path(), ec);
        }

        std::ofstream file(ixprojPath, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            SetError(outError, "Failed to open .ixproj file for writing.");
            return false;
        }

        const ProjectModuleFlags effectiveModules = manifest.enabledModules | ProjectModuleFlags::Core;

        file << "# Ixion Engine Project Manifest\n";
        file << "[project]\n";
        file << "format_version=" << (manifest.formatVersion > 0U ? manifest.formatVersion : 1U) << "\n";
        file << "name=" << manifest.name << "\n";
        file << "template=" << ToString(manifest.templateType) << "\n";
        file << "target_tier=" << TierLevelKeyString(manifest.targetTier) << "\n";
        file << "default_scene=" << manifest.defaultScene << "\n";
        file << "\n";

        file << "[modules]\n";
        for (const ProjectModuleFlags mod : kAllProjectModules) {
            file << ToString(mod) << "=" << (HasFlag(effectiveModules, mod) ? "true" : "false") << "\n";
        }
        file << "\n";

        file << "[scenes]\n";
        for (usize i = 0U; i < manifest.sceneFiles.size(); ++i) {
            if (!manifest.sceneFiles[i].empty()) {
                file << "scene_" << i << "=" << manifest.sceneFiles[i] << "\n";
            }
        }

        file.flush();
        if (!file.good()) {
            SetError(outError, "Write error while saving .ixproj file.");
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        SetError(outError, e.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error saving .ixproj manifest.");
        return false;
    }
}

bool LoadProjectManifest(const std::filesystem::path& ixprojPath,
                         ProjectManifest& outManifest,
                         std::string* outError) noexcept {
    if (outError != nullptr) {
        outError->clear();
    }
    if (ixprojPath.empty()) {
        SetError(outError, "Manifest path is empty.");
        return false;
    }

    try {
        std::ifstream file(ixprojPath, std::ios::binary);
        if (!file.is_open()) {
            SetError(outError, "Could not open .ixproj file.");
            return false;
        }

        ProjectManifest parsed{};
        parsed.enabledModules = ProjectModuleFlags::Core;
        parsed.sceneFiles.clear();
        parsed.name.clear();
        parsed.rootDirectory = ixprojPath.has_parent_path() ? ixprojPath.parent_path() : std::filesystem::path{};

        bool        sawProjectSection = false;
        bool        sawName           = false;
        bool        sawAnyContent     = false;
        std::string currentSection{};
        std::string line{};

        while (std::getline(file, line)) {
            const std::string trimmed = Trim(line);
            if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
                continue;
            }
            sawAnyContent = true;

            if (trimmed.front() == '[' && trimmed.back() == ']') {
                currentSection = Trim(std::string_view(trimmed).substr(1U, trimmed.size() - 2U));
                if (currentSection == "project") {
                    sawProjectSection = true;
                }
                continue;
            }

            const usize eqPos = trimmed.find('=');
            if (eqPos == std::string::npos) {
                SetError(outError, "Malformed key=value line in .ixproj manifest.");
                return false;
            }

            const std::string key = Trim(std::string_view(trimmed).substr(0U, eqPos));
            const std::string val = Trim(std::string_view(trimmed).substr(eqPos + 1U));
            if (key.empty()) {
                SetError(outError, "Empty key in .ixproj manifest.");
                return false;
            }

            if (currentSection == "project") {
                if (key == "format_version") {
                    char* endPtr = nullptr;
                    const unsigned long v = std::strtoul(val.c_str(), &endPtr, 10);
                    if (endPtr == val.c_str() || *endPtr != '\0' || v == 0UL || v > 100UL) {
                        SetError(outError, "Invalid format_version in .ixproj manifest.");
                        return false;
                    }
                    parsed.formatVersion = static_cast<u32>(v);
                } else if (key == "name") {
                    if (val.empty()) {
                        SetError(outError, "Empty project name in .ixproj manifest.");
                        return false;
                    }
                    parsed.name = val;
                    sawName     = true;
                } else if (key == "template") {
                    if (!ParseProjectTemplate(val, parsed.templateType)) {
                        SetError(outError, "Unknown project template in .ixproj manifest.");
                        return false;
                    }
                } else if (key == "target_tier") {
                    if (!ParseTierLevel(val, parsed.targetTier)) {
                        SetError(outError, "Unknown target_tier in .ixproj manifest.");
                        return false;
                    }
                } else if (key == "default_scene") {
                    parsed.defaultScene = val;
                }
            } else if (currentSection == "modules") {
                const ProjectModuleFlags modFlag = ParseModuleFlagByName(key);
                if (modFlag != ProjectModuleFlags::None) {
                    bool enabled = false;
                    if (!ParseBoolValue(val, enabled)) {
                        SetError(outError, "Invalid boolean in [modules] section.");
                        return false;
                    }
                    if (enabled) {
                        parsed.enabledModules = parsed.enabledModules | modFlag;
                    } else if (modFlag != ProjectModuleFlags::Core) {
                        parsed.enabledModules = static_cast<ProjectModuleFlags>(
                            static_cast<u32>(parsed.enabledModules) & ~static_cast<u32>(modFlag));
                    }
                }
            } else if (currentSection == "scenes") {
                if (!val.empty()) {
                    parsed.sceneFiles.push_back(val);
                }
            }
        }

        if (!sawAnyContent || !sawProjectSection || !sawName) {
            SetError(outError, "Invalid or incomplete .ixproj manifest (missing [project] or name).");
            return false;
        }

        // Core module is always mandatory.
        parsed.enabledModules = parsed.enabledModules | ProjectModuleFlags::Core;
        outManifest           = std::move(parsed);
        return true;
    } catch (const std::exception& e) {
        SetError(outError, e.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error loading .ixproj manifest.");
        return false;
    }
}

bool CreateProjectOnDisk(const ProjectManifest& manifest,
                         std::filesystem::path* outManifestPath,
                         std::string* outError) noexcept {
    if (outError != nullptr) {
        outError->clear();
    }
    if (manifest.rootDirectory.empty() || manifest.name.empty()) {
        SetError(outError, "Project root directory or project name is empty.");
        return false;
    }

    try {
        std::error_code ec{};
        std::filesystem::create_directories(manifest.rootDirectory, ec);
        if (ec) {
            SetError(outError, "Failed to create project root directory.");
            return false;
        }

        const std::array<const char*, 3> subdirs{"assets", "scenes", "exports"};
        for (const char* sub : subdirs) {
            std::filesystem::create_directories(manifest.rootDirectory / sub, ec);
            if (ec) {
                SetError(outError, "Failed to create standard project subdirectories.");
                return false;
            }
        }

        const std::string           safeName     = SanitizeFilename(manifest.name);
        const std::filesystem::path manifestPath = manifest.rootDirectory / (safeName + ".ixproj");

        ProjectManifest toSave = manifest;
        toSave.enabledModules  = toSave.enabledModules | ProjectModuleFlags::Core;
        if (!SaveProjectManifest(manifestPath, toSave, outError)) {
            return false;
        }

        if (outManifestPath != nullptr) {
            *outManifestPath = manifestPath;
        }
        return true;
    } catch (const std::exception& e) {
        SetError(outError, e.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error creating project on disk.");
        return false;
    }
}

} // namespace ixion
