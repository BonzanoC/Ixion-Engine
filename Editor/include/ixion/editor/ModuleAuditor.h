#pragma once

#include "ixion/core/Types.h"
#include "ixion/editor/ProjectManifest.h"
#include "ixion/engine/Scene.h"

#include <string>
#include <vector>

namespace ixion {

class ForwardPlusRenderer;

struct ModuleUsageReference {
    std::string sceneName{};
    std::string entityName{};
    std::string componentName{};
    std::string detail{};
    Entity      entity = kNullEntity;
};

struct ModuleAuditReport {
    ProjectModuleFlags                moduleFlag          = ProjectModuleFlags::None;
    bool                              isRequiredCore      = false;
    bool                              hasActiveUsage      = false;
    u32                               affectedEntityCount = 0U;
    std::vector<ModuleUsageReference> references{};
    std::string                       summary{};
};

struct ModuleAuditContext {
    const Scene*               activeScene     = nullptr;
    const char*                activeSceneName = "ActiveScene";
    const ForwardPlusRenderer* renderer        = nullptr; // Optional: inspects emissive materials for BloomHdr
    bool                       iblEnabled      = false;
    bool                       telemetryActive = false;
};

ModuleAuditReport AuditModuleRemoval(ProjectModuleFlags moduleFlag,
                                     const ModuleAuditContext& context) noexcept;

} // namespace ixion
