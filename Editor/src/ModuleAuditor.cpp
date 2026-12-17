#include "ixion/editor/ModuleAuditor.h"

#include "ixion/engine/Light.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshComponent.h"
#include "ixion/render/ForwardPlusRenderer.h"

#include <cstdio>
#include <unordered_set>

namespace ixion {
namespace {

std::string ResolveEntityName(const Scene& scene, Entity entity) {
    const auto& reg = scene.GetRegistry();
    if (const auto* tag = reg.try_get<TagComponent>(entity); tag != nullptr && tag->name[0] != '\0') {
        return std::string(tag->name);
    }
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "Entity#%u", static_cast<u32>(entt::to_integral(entity)));
    return std::string(buf);
}

} // namespace

ModuleAuditReport AuditModuleRemoval(ProjectModuleFlags moduleFlag,
                                     const ModuleAuditContext& context) noexcept {
    ModuleAuditReport report{};
    report.moduleFlag = moduleFlag;

    const std::string sceneName =
        (context.activeSceneName != nullptr && context.activeSceneName[0] != '\0')
            ? std::string(context.activeSceneName)
            : std::string("ActiveScene");

    try {
        switch (moduleFlag) {
            case ProjectModuleFlags::Core: {
                report.isRequiredCore = true;
                report.hasActiveUsage = true;
                report.summary        = "Core is required by the Ixion runtime and cannot be disabled.";
                return report;
            }

            case ProjectModuleFlags::Render3D: {
                if (context.activeScene != nullptr) {
                    const auto& reg = context.activeScene->GetRegistry();
                    std::unordered_set<u32> affected{};

                    const auto meshView = reg.view<const MeshComponent>();
                    for (const Entity entity : meshView) {
                        const auto& mc = meshView.get<const MeshComponent>(entity);
                        affected.insert(static_cast<u32>(entt::to_integral(entity)));
                        char detail[96]{};
                        std::snprintf(detail, sizeof(detail),
                                      "meshAssetId=%u, materialAssetId=%u, visible=%s",
                                      mc.meshAssetId, mc.materialAssetId, mc.visible ? "true" : "false");
                        report.references.push_back(ModuleUsageReference{
                            sceneName,
                            ResolveEntityName(*context.activeScene, entity),
                            "MeshComponent",
                            detail,
                            entity
                        });
                    }

                    const auto lightView = reg.view<const LightComponent>();
                    for (const Entity entity : lightView) {
                        const auto& lc = lightView.get<const LightComponent>(entity);
                        affected.insert(static_cast<u32>(entt::to_integral(entity)));
                        char detail[96]{};
                        std::snprintf(detail, sizeof(detail),
                                      "intensity=%.2f, enabled=%s, castShadows=%s",
                                      lc.intensity, lc.enabled ? "true" : "false", lc.castShadows ? "true" : "false");
                        report.references.push_back(ModuleUsageReference{
                            sceneName,
                            ResolveEntityName(*context.activeScene, entity),
                            "LightComponent",
                            detail,
                            entity
                        });
                    }

                    report.affectedEntityCount = static_cast<u32>(affected.size());
                    report.hasActiveUsage      = !report.references.empty();
                }

                if (report.hasActiveUsage) {
                    report.summary = "Disabling Render3D affects " +
                                     std::to_string(report.affectedEntityCount) +
                                     " entity/entities with 3D meshes or lights in '" + sceneName + "'.";
                } else {
                    report.summary = "No active 3D mesh or light components found in '" + sceneName + "'.";
                }
                return report;
            }

            case ProjectModuleFlags::CsmShadows: {
                if (context.activeScene != nullptr) {
                    const auto& reg = context.activeScene->GetRegistry();
                    const auto lightView = reg.view<const LightComponent>();
                    for (const Entity entity : lightView) {
                        const auto& lc = lightView.get<const LightComponent>(entity);
                        if (lc.enabled && lc.castShadows) {
                            ++report.affectedEntityCount;
                            char detail[96]{};
                            std::snprintf(detail, sizeof(detail),
                                          "type=%u, intensity=%.2f, castShadows=true",
                                          static_cast<u32>(lc.type), lc.intensity);
                            report.references.push_back(ModuleUsageReference{
                                sceneName,
                                ResolveEntityName(*context.activeScene, entity),
                                "LightComponent",
                                detail,
                                entity
                            });
                        }
                    }
                    report.hasActiveUsage = !report.references.empty();
                }

                if (report.hasActiveUsage) {
                    report.summary = "Disabling CsmShadows removes shadow casting from " +
                                     std::to_string(report.affectedEntityCount) +
                                     " active light(s) in '" + sceneName + "'.";
                } else {
                    report.summary = "No enabled shadow-casting lights found in '" + sceneName + "'.";
                }
                return report;
            }

            case ProjectModuleFlags::BloomHdr: {
                if (context.activeScene != nullptr && context.renderer != nullptr) {
                    const auto& reg = context.activeScene->GetRegistry();
                    const auto meshView = reg.view<const MeshComponent>();
                    for (const Entity entity : meshView) {
                        const auto& mc = meshView.get<const MeshComponent>(entity);
                        const MaterialData* mat = context.renderer->GetMaterialData(mc.materialAssetId);
                        if (mat == nullptr) {
                            continue;
                        }
                        if (mat->emissiveFactor.x > 0.01f ||
                            mat->emissiveFactor.y > 0.01f ||
                            mat->emissiveFactor.z > 0.01f) {
                            ++report.affectedEntityCount;
                            char detail[128]{};
                            std::snprintf(detail, sizeof(detail),
                                          "materialAssetId=%u, emissive=(%.2f, %.2f, %.2f)",
                                          mc.materialAssetId,
                                          mat->emissiveFactor.x,
                                          mat->emissiveFactor.y,
                                          mat->emissiveFactor.z);
                            report.references.push_back(ModuleUsageReference{
                                sceneName,
                                ResolveEntityName(*context.activeScene, entity),
                                "MeshComponent (Emissive Material)",
                                detail,
                                entity
                            });
                        }
                    }
                    report.hasActiveUsage = !report.references.empty();
                }

                if (report.hasActiveUsage) {
                    report.summary = "Disabling BloomHdr affects " +
                                     std::to_string(report.affectedEntityCount) +
                                     " entity/entities using HDR emissive materials in '" + sceneName + "'.";
                } else {
                    report.summary = "No HDR emissive materials detected in '" + sceneName + "'.";
                }
                return report;
            }

            case ProjectModuleFlags::IblEnvironment: {
                if (context.iblEnabled) {
                    report.hasActiveUsage      = true;
                    report.affectedEntityCount = 0U;
                    report.references.push_back(ModuleUsageReference{
                        sceneName,
                        "<SceneEnvironment>",
                        "IblEnvironment",
                        "IBL ambient/specular reflections are currently active.",
                        kNullEntity
                    });
                    report.summary = "IBL environment lighting is active in '" + sceneName + "'.";
                } else {
                    report.hasActiveUsage = false;
                    report.summary        = "IBL environment lighting is currently disabled.";
                }
                return report;
            }

            case ProjectModuleFlags::Telemetry: {
                if (context.telemetryActive) {
                    report.hasActiveUsage      = true;
                    report.affectedEntityCount = 0U;
                    report.references.push_back(ModuleUsageReference{
                        sceneName,
                        "<TelemetryStream>",
                        "Telemetry",
                        "Telemetry stream is currently active.",
                        kNullEntity
                    });
                    report.summary = "Telemetry module is currently active.";
                } else {
                    report.hasActiveUsage = false;
                    report.summary        = "No active telemetry streams detected.";
                }
                return report;
            }

            case ProjectModuleFlags::EditorImPlot:
                report.hasActiveUsage = false;
                report.summary        = "EditorImPlot only affects Editor plotting panels (zero exported runtime impact).";
                return report;

            case ProjectModuleFlags::EditorImGuizmo:
                report.hasActiveUsage = false;
                report.summary        = "EditorImGuizmo only affects Editor viewport gizmos (zero exported runtime impact).";
                return report;

            case ProjectModuleFlags::None:
            default:
                report.hasActiveUsage = false;
                report.summary        = "No module selected.";
                return report;
        }
    } catch (...) {
        report.summary = "Module audit encountered an unexpected error.";
        return report;
    }
}

} // namespace ixion
