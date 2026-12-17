#include "ixion/engine/SceneSerializer.h"

#include "ixion/engine/Camera.h"
#include "ixion/engine/Light.h"
#include "ixion/engine/MeshComponent.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace ixion {

namespace {

constexpr u32 kSupportedIxSceneVersion = 1U;

std::string SanitizeSingleLine(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) {
        if (ch == '\r' || ch == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string_view Trim(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool ParseU32(std::string_view sv, u32& outVal) noexcept {
    try {
        std::istringstream iss{std::string(sv)};
        iss.imbue(std::locale::classic());
        u64 tmp = 0;
        iss >> tmp;
        if (iss.fail() || !iss.eof() || tmp > 0xFFFFFFFFULL) {
            return false;
        }
        outVal = static_cast<u32>(tmp);
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseI32(std::string_view sv, i32& outVal) noexcept {
    try {
        std::istringstream iss{std::string(sv)};
        iss.imbue(std::locale::classic());
        i32 tmp = 0;
        iss >> tmp;
        if (iss.fail() || !iss.eof()) {
            return false;
        }
        outVal = tmp;
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseF32(std::string_view sv, f32& outVal) noexcept {
    try {
        std::istringstream iss{std::string(sv)};
        iss.imbue(std::locale::classic());
        f32 tmp = 0.0f;
        iss >> tmp;
        if (iss.fail() || !iss.eof() || !std::isfinite(tmp)) {
            return false;
        }
        outVal = tmp;
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseBool(std::string_view sv, bool& outVal) noexcept {
    if (sv == "1" || sv == "true" || sv == "True" || sv == "TRUE") {
        outVal = true;
        return true;
    }
    if (sv == "0" || sv == "false" || sv == "False" || sv == "FALSE") {
        outVal = false;
        return true;
    }
    return false;
}

bool ParseVec3(std::string_view sv, Vec3& outVal) noexcept {
    try {
        std::istringstream iss{std::string(sv)};
        iss.imbue(std::locale::classic());
        Vec3 v{};
        iss >> v.x >> v.y >> v.z;
        if (iss.fail() || !iss.eof()) {
            return false;
        }
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            return false;
        }
        outVal = v;
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseVec4(std::string_view sv, Vec4& outVal) noexcept {
    try {
        std::istringstream iss{std::string(sv)};
        iss.imbue(std::locale::classic());
        Vec4 v{};
        iss >> v.x >> v.y >> v.z >> v.w;
        if (iss.fail() || !iss.eof()) {
            return false;
        }
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || !std::isfinite(v.w)) {
            return false;
        }
        outVal = v;
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseAlphaMode(std::string_view sv, MaterialAlphaMode& outVal) noexcept {
    if (sv == "opaque" || sv == "Opaque" || sv == "OPAQUE") {
        outVal = MaterialAlphaMode::Opaque;
        return true;
    }
    if (sv == "mask" || sv == "Mask" || sv == "MASK") {
        outVal = MaterialAlphaMode::Mask;
        return true;
    }
    if (sv == "blend" || sv == "Blend" || sv == "BLEND") {
        outVal = MaterialAlphaMode::Blend;
        return true;
    }
    u32 raw = 0U;
    if (ParseU32(sv, raw) && raw <= static_cast<u32>(MaterialAlphaMode::Blend)) {
        outVal = static_cast<MaterialAlphaMode>(raw);
        return true;
    }
    return false;
}

bool ParseProceduralTexture(std::string_view sv, std::string& outVal) noexcept {
    try {
        if (sv.empty() || sv == "none" || sv == "None" || sv == "NONE") {
            outVal = "none";
            return true;
        }
        if (sv == "checkerboard" || sv == "Checkerboard" || sv == "CHECKERBOARD") {
            outVal = "checkerboard";
            return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

bool ParseQuatXYZW(std::string_view sv, Quat& outVal) noexcept {
    try {
        std::istringstream iss{std::string(sv)};
        iss.imbue(std::locale::classic());
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 z = 0.0f;
        f32 w = 1.0f;
        iss >> x >> y >> z >> w;
        if (iss.fail() || !iss.eof()) {
            return false;
        }
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(w)) {
            return false;
        }
        Quat q(w, x, y, z);
        const f32 len = glm::length(q);
        outVal = (len > 1e-6f) ? (q / len) : Quat(1.0f, 0.0f, 0.0f, 0.0f);
        return true;
    } catch (...) {
        return false;
    }
}

void CollectSubtreePreOrder(const entt::registry& reg,
                            Entity entity,
                            std::vector<Entity>& outOrdered,
                            std::unordered_set<Entity>& visited) {
    if (entity == kNullEntity || !reg.valid(entity) || visited.contains(entity)) {
        return;
    }
    visited.insert(entity);
    outOrdered.push_back(entity);

    if (const auto* rel = reg.try_get<RelationshipComponent>(entity)) {
        Entity child = rel->firstChild;
        while (child != kNullEntity && reg.valid(child)) {
            CollectSubtreePreOrder(reg, child, outOrdered, visited);
            const auto* childRel = reg.try_get<RelationshipComponent>(child);
            child = (childRel != nullptr) ? childRel->nextSibling : kNullEntity;
        }
    }
}

std::vector<Entity> CollectEntitiesDeterministic(const Scene& scene) {
    const auto& reg = scene.GetRegistry();
    std::vector<Entity> ordered;
    ordered.reserve(scene.GetEntityCount());
    std::unordered_set<Entity> visited;

    // Collect roots first so parents always appear before children
    std::vector<Entity> roots;
    auto view = reg.view<TagComponent, TransformComponent, RelationshipComponent>();
    for (const Entity entity : view) {
        const auto& rel = view.get<RelationshipComponent>(entity);
        if (rel.parent == kNullEntity || !reg.valid(rel.parent)) {
            roots.push_back(entity);
        }
    }
    // EnTT views iterate in reverse insertion order; reverse roots so creation order is preserved
    std::reverse(roots.begin(), roots.end());

    for (const Entity root : roots) {
        CollectSubtreePreOrder(reg, root, ordered, visited);
    }

    // Safety net for any entity not reachable from roots
    for (const Entity entity : view) {
        if (!visited.contains(entity)) {
            CollectSubtreePreOrder(reg, entity, ordered, visited);
        }
    }
    return ordered;
}

struct ParsedEntityRecord {
    i32         id     = -1;
    i32         parent = -1;
    std::string name{"Entity"};
    Vec3        pos{0.0f, 0.0f, 0.0f};
    Quat        rot{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3        scale{1.0f, 1.0f, 1.0f};

    bool          hasMesh = false;
    MeshComponent mesh{};
    std::string   primitiveKind{"none"};

    bool           hasLight = false;
    LightComponent light{};

    bool             hasCamera        = false;
    CameraProjection camProjection    = CameraProjection::Perspective;
    f32              camFovY          = math::ToRadians(60.0f);
    f32              camOrthoSize     = 5.0f;
    f32              camNearPlane     = 0.1f;
    f32              camFarPlane      = 500.0f;
    bool             camIsPrimary     = false;
};

void SetError(std::string* outError, std::string_view msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = std::string(msg);
        } catch (...) {
        }
    }
}

} // namespace

std::string_view SceneSerializationMetadata::FindMeshPrimitiveKind(u32 meshAssetId) const noexcept {
    for (const auto& [id, kind] : meshPrimitiveKinds) {
        if (id == meshAssetId) {
            return kind;
        }
    }
    return "none";
}

std::string_view SceneSerializationMetadata::FindEntityPrimitiveKind(Entity entity) const noexcept {
    for (const auto& [ent, kind] : entityPrimitiveKinds) {
        if (ent == entity) {
            return kind;
        }
    }
    return "none";
}

const SerializedMaterialEntry* SceneSerializationMetadata::FindMaterial(u32 materialAssetId) const noexcept {
    for (const SerializedMaterialEntry& entry : materials) {
        if (entry.materialAssetId == materialAssetId) {
            return &entry;
        }
    }
    return nullptr;
}

bool SerializeSceneToString(const Scene& scene,
                            std::string& outText,
                            const SceneSerializationMetadata* meta,
                            std::string* outError) noexcept {
    try {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(9);

        oss << "ixscene_version=" << kSupportedIxSceneVersion << '\n';
        oss << "[scene_meta]\n";
        if (meta != nullptr) {
            oss << "sourceGltf=" << SanitizeSingleLine(meta->sourceGltf) << '\n';
            oss << "environmentHdr=" << SanitizeSingleLine(meta->environmentHdr) << '\n';
            const std::string preset = meta->proceduralPreset.empty()
                                           ? std::string("none")
                                           : SanitizeSingleLine(meta->proceduralPreset);
            oss << "proceduralPreset=" << preset << '\n';
        } else {
            oss << "sourceGltf=\n";
            oss << "environmentHdr=\n";
            oss << "proceduralPreset=none\n";
        }

        if (meta != nullptr && !meta->materials.empty()) {
            std::vector<SerializedMaterialEntry> sortedMaterials = meta->materials;
            std::sort(sortedMaterials.begin(), sortedMaterials.end(),
                      [](const SerializedMaterialEntry& a, const SerializedMaterialEntry& b) {
                          return a.materialAssetId < b.materialAssetId;
                      });

            u32 lastWrittenId = 0U;
            for (const SerializedMaterialEntry& mat : sortedMaterials) {
                if (mat.materialAssetId == 0U || mat.materialAssetId == lastWrittenId) {
                    continue;
                }
                lastWrittenId = mat.materialAssetId;

                const std::string procTex =
                    (mat.proceduralTexture == "checkerboard") ? std::string("checkerboard") : std::string("none");

                oss << '\n';
                oss << "[material." << mat.materialAssetId << "]\n";
                oss << "name=" << SanitizeSingleLine(mat.name) << '\n';
                oss << "baseColor=" << mat.baseColorFactor.x << ' ' << mat.baseColorFactor.y << ' '
                    << mat.baseColorFactor.z << ' ' << mat.baseColorFactor.w << '\n';
                oss << "metallic=" << mat.metallicFactor << '\n';
                oss << "roughness=" << mat.roughnessFactor << '\n';
                oss << "emissive=" << mat.emissiveFactor.x << ' ' << mat.emissiveFactor.y << ' '
                    << mat.emissiveFactor.z << '\n';
                oss << "occlusionStrength=" << mat.occlusionStrength << '\n';
                oss << "alphaMode=" << static_cast<u32>(mat.alphaMode) << '\n';
                oss << "alphaCutoff=" << mat.alphaCutoff << '\n';
                oss << "doubleSided=" << (mat.doubleSided ? 1 : 0) << '\n';
                oss << "proceduralTexture=" << procTex << '\n';
            }
        }

        const std::vector<Entity> entities = CollectEntitiesDeterministic(scene);
        std::unordered_map<Entity, i32> idMap;
        idMap.reserve(entities.size());
        for (usize i = 0; i < entities.size(); ++i) {
            idMap.emplace(entities[i], static_cast<i32>(i));
        }

        const auto& reg = scene.GetRegistry();
        for (usize i = 0; i < entities.size(); ++i) {
            const Entity entity = entities[i];
            const auto& tag = reg.get<TagComponent>(entity);
            const auto& tr  = reg.get<TransformComponent>(entity);
            const auto& rel = reg.get<RelationshipComponent>(entity);

            i32 parentId = -1;
            if (rel.parent != kNullEntity) {
                const auto it = idMap.find(rel.parent);
                if (it != idMap.end()) {
                    parentId = it->second;
                }
            }

            oss << '\n';
            oss << "[entity." << i << "]\n";
            oss << "id=" << i << '\n';
            oss << "parent=" << parentId << '\n';
            oss << "name=" << SanitizeSingleLine(tag.name) << '\n';
            oss << "pos=" << tr.local.position.x << ' ' << tr.local.position.y << ' ' << tr.local.position.z << '\n';
            oss << "rot=" << tr.local.rotation.x << ' ' << tr.local.rotation.y << ' ' << tr.local.rotation.z << ' ' << tr.local.rotation.w << '\n';
            oss << "scale=" << tr.local.scale.x << ' ' << tr.local.scale.y << ' ' << tr.local.scale.z << '\n';

            if (const auto* mesh = reg.try_get<MeshComponent>(entity)) {
                std::string_view primitiveKind = "none";
                if (meta != nullptr) {
                    const std::string_view entityKind = meta->FindEntityPrimitiveKind(entity);
                    if (!entityKind.empty() && entityKind != "none") {
                        primitiveKind = entityKind;
                    } else {
                        const std::string_view meshKind = meta->FindMeshPrimitiveKind(mesh->meshAssetId);
                        if (!meshKind.empty()) {
                            primitiveKind = meshKind;
                        }
                    }
                }

                const Vec3 bMin = mesh->localBounds.IsValid() ? mesh->localBounds.min : Vec3(-0.5f);
                const Vec3 bMax = mesh->localBounds.IsValid() ? mesh->localBounds.max : Vec3(0.5f);

                oss << "[mesh]\n";
                oss << "meshAssetId=" << mesh->meshAssetId << '\n';
                oss << "materialAssetId=" << mesh->materialAssetId << '\n';
                oss << "boundsMin=" << bMin.x << ' ' << bMin.y << ' ' << bMin.z << '\n';
                oss << "boundsMax=" << bMax.x << ' ' << bMax.y << ' ' << bMax.z << '\n';
                oss << "visible=" << (mesh->visible ? 1 : 0) << '\n';
                oss << "primitiveKind=" << SanitizeSingleLine(primitiveKind) << '\n';
            }

            if (const auto* light = reg.try_get<LightComponent>(entity)) {
                oss << "[light]\n";
                oss << "type=" << static_cast<u32>(light->type) << '\n';
                oss << "color=" << light->color.x << ' ' << light->color.y << ' ' << light->color.z << '\n';
                oss << "intensity=" << light->intensity << '\n';
                oss << "range=" << light->range << '\n';
                oss << "innerCone=" << light->innerConeAngleRadians << '\n';
                oss << "outerCone=" << light->outerConeAngleRadians << '\n';
                oss << "enabled=" << (light->enabled ? 1 : 0) << '\n';
                oss << "castShadows=" << (light->castShadows ? 1 : 0) << '\n';
            }

            if (const auto* cam = reg.try_get<CameraComponent>(entity)) {
                oss << "[camera]\n";
                oss << "projection=" << static_cast<u32>(cam->camera.GetProjection()) << '\n';
                oss << "fovY=" << cam->camera.GetFovYRadians() << '\n';
                oss << "orthoSize=" << cam->camera.GetOrthoSize() << '\n';
                oss << "nearPlane=" << cam->camera.GetNearPlane() << '\n';
                oss << "farPlane=" << cam->camera.GetFarPlane() << '\n';
                oss << "isPrimary=" << (cam->isPrimary ? 1 : 0) << '\n';
            }
        }

        outText = oss.str();
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetError(outError, ex.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error while serializing .ixscene");
        return false;
    }
}

bool DeserializeSceneFromString(std::string_view text,
                                Scene& outScene,
                                SceneSerializationMetadata* outMeta,
                                std::string* outError) noexcept {
    try {
        enum class Section : u8 {
            None = 0,
            Meta,
            Material,
            Entity,
            Mesh,
            Light,
            Camera
        };

        bool                       sawVersion = false;
        Section                    section    = Section::None;
        SceneSerializationMetadata parsedMeta{};
        std::vector<ParsedEntityRecord> records;
        std::unordered_set<u32>         seenMaterialIds;

        usize pos        = 0;
        usize lineNumber = 0;

        // Strip optional UTF-8 BOM (0xEF 0xBB 0xBF) for Windows text-editor compatibility
        if (text.size() >= 3U &&
            static_cast<u8>(text[0]) == 0xEFU &&
            static_cast<u8>(text[1]) == 0xBBU &&
            static_cast<u8>(text[2]) == 0xBFU) {
            pos = 3U;
        }

        while (pos < text.size()) {
            const usize nextNl = text.find('\n', pos);
            const std::string_view rawLine = (nextNl == std::string_view::npos)
                                                 ? text.substr(pos)
                                                 : text.substr(pos, nextNl - pos);
            pos = (nextNl == std::string_view::npos) ? text.size() : (nextNl + 1);
            ++lineNumber;

            const std::string_view line = Trim(rawLine);
            if (line.empty() || line.front() == '#') {
                continue;
            }

            if (!sawVersion) {
                const usize eq = line.find('=');
                if (eq == std::string_view::npos) {
                    SetError(outError, "Missing ixscene_version header");
                    return false;
                }
                const std::string_view key = Trim(line.substr(0, eq));
                const std::string_view val = Trim(line.substr(eq + 1));
                u32 version = 0;
                if (key != "ixscene_version" || !ParseU32(val, version) || version != kSupportedIxSceneVersion) {
                    SetError(outError, "Invalid or unsupported ixscene_version header");
                    return false;
                }
                sawVersion = true;
                continue;
            }

            if (line.front() == '[' && line.back() == ']') {
                const std::string_view header = line.substr(1, line.size() - 2);
                if (header == "scene_meta") {
                    section = Section::Meta;
                } else if (header.starts_with("material.")) {
                    const std::string_view idSv = header.substr(9U);
                    u32 matId = 0U;
                    if (!ParseU32(idSv, matId) || matId == 0U) {
                        SetError(outError, "Invalid material section id at line " + std::to_string(lineNumber));
                        return false;
                    }
                    if (!seenMaterialIds.insert(matId).second) {
                        SetError(outError, "Duplicate material section id in .ixscene: " + std::to_string(matId));
                        return false;
                    }
                    SerializedMaterialEntry entry{};
                    entry.materialAssetId = matId;
                    entry.name            = "Material_" + std::to_string(matId);
                    parsedMeta.materials.push_back(std::move(entry));
                    section = Section::Material;
                } else if (header.starts_with("entity.")) {
                    ParsedEntityRecord rec{};
                    rec.id = static_cast<i32>(records.size());
                    records.push_back(std::move(rec));
                    section = Section::Entity;
                } else if (header == "mesh") {
                    if (records.empty()) {
                        SetError(outError, "[mesh] section appeared before any [entity.<n>]");
                        return false;
                    }
                    records.back().hasMesh = true;
                    section = Section::Mesh;
                } else if (header == "light") {
                    if (records.empty()) {
                        SetError(outError, "[light] section appeared before any [entity.<n>]");
                        return false;
                    }
                    records.back().hasLight = true;
                    section = Section::Light;
                } else if (header == "camera") {
                    if (records.empty()) {
                        SetError(outError, "[camera] section appeared before any [entity.<n>]");
                        return false;
                    }
                    records.back().hasCamera = true;
                    section = Section::Camera;
                } else {
                    SetError(outError, "Unknown section header in .ixscene");
                    return false;
                }
                continue;
            }

            const usize eq = line.find('=');
            if (eq == std::string_view::npos) {
                SetError(outError, "Malformed key=value line at line " + std::to_string(lineNumber));
                return false;
            }
            const std::string_view key = Trim(line.substr(0, eq));
            const std::string_view val = Trim(line.substr(eq + 1));

            if (section == Section::Meta) {
                if (key == "sourceGltf") {
                    parsedMeta.sourceGltf = std::string(val);
                } else if (key == "environmentHdr") {
                    parsedMeta.environmentHdr = std::string(val);
                } else if (key == "proceduralPreset") {
                    parsedMeta.proceduralPreset = val.empty() ? std::string("none") : std::string(val);
                }
            } else if (section == Section::Material) {
                auto& mat = parsedMeta.materials.back();
                if (key == "name") {
                    mat.name = std::string(val);
                } else if (key == "baseColor") {
                    if (!ParseVec4(val, mat.baseColorFactor)) {
                        SetError(outError, "Invalid material baseColor at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "metallic") {
                    if (!ParseF32(val, mat.metallicFactor)) {
                        SetError(outError, "Invalid material metallic at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "roughness") {
                    if (!ParseF32(val, mat.roughnessFactor)) {
                        SetError(outError, "Invalid material roughness at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "emissive") {
                    if (!ParseVec3(val, mat.emissiveFactor)) {
                        SetError(outError, "Invalid material emissive at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "occlusionStrength") {
                    if (!ParseF32(val, mat.occlusionStrength)) {
                        SetError(outError, "Invalid material occlusionStrength at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "alphaMode") {
                    if (!ParseAlphaMode(val, mat.alphaMode)) {
                        SetError(outError, "Invalid material alphaMode at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "alphaCutoff") {
                    if (!ParseF32(val, mat.alphaCutoff)) {
                        SetError(outError, "Invalid material alphaCutoff at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "doubleSided") {
                    if (!ParseBool(val, mat.doubleSided)) {
                        SetError(outError, "Invalid material doubleSided at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "proceduralTexture") {
                    if (!ParseProceduralTexture(val, mat.proceduralTexture)) {
                        SetError(outError, "Invalid material proceduralTexture at line " + std::to_string(lineNumber));
                        return false;
                    }
                }
            } else if (section == Section::Entity) {
                auto& rec = records.back();
                if (key == "id") {
                    if (!ParseI32(val, rec.id) || rec.id < 0) {
                        SetError(outError, "Invalid entity id at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "parent") {
                    if (!ParseI32(val, rec.parent) || rec.parent < -1) {
                        SetError(outError, "Invalid entity parent at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "name") {
                    rec.name = std::string(val);
                } else if (key == "pos") {
                    if (!ParseVec3(val, rec.pos)) {
                        SetError(outError, "Invalid entity pos at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "rot") {
                    if (!ParseQuatXYZW(val, rec.rot)) {
                        SetError(outError, "Invalid entity rot at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "scale") {
                    if (!ParseVec3(val, rec.scale)) {
                        SetError(outError, "Invalid entity scale at line " + std::to_string(lineNumber));
                        return false;
                    }
                }
            } else if (section == Section::Mesh) {
                auto& rec = records.back();
                if (key == "meshAssetId") {
                    if (!ParseU32(val, rec.mesh.meshAssetId)) {
                        SetError(outError, "Invalid meshAssetId at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "materialAssetId") {
                    if (!ParseU32(val, rec.mesh.materialAssetId)) {
                        SetError(outError, "Invalid materialAssetId at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "boundsMin") {
                    if (!ParseVec3(val, rec.mesh.localBounds.min)) {
                        SetError(outError, "Invalid boundsMin at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "boundsMax") {
                    if (!ParseVec3(val, rec.mesh.localBounds.max)) {
                        SetError(outError, "Invalid boundsMax at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "visible") {
                    if (!ParseBool(val, rec.mesh.visible)) {
                        SetError(outError, "Invalid visible flag at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "primitiveKind") {
                    rec.primitiveKind = val.empty() ? std::string("none") : std::string(val);
                }
            } else if (section == Section::Light) {
                auto& rec = records.back();
                if (key == "type") {
                    u32 rawType = 1U;
                    if (!ParseU32(val, rawType) || rawType > static_cast<u32>(LightType::Spot)) {
                        SetError(outError, "Invalid light type at line " + std::to_string(lineNumber));
                        return false;
                    }
                    rec.light.type = static_cast<LightType>(rawType);
                } else if (key == "color") {
                    if (!ParseVec3(val, rec.light.color)) {
                        SetError(outError, "Invalid light color at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "intensity") {
                    if (!ParseF32(val, rec.light.intensity)) {
                        SetError(outError, "Invalid light intensity at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "range") {
                    if (!ParseF32(val, rec.light.range)) {
                        SetError(outError, "Invalid light range at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "innerCone") {
                    if (!ParseF32(val, rec.light.innerConeAngleRadians)) {
                        SetError(outError, "Invalid light innerCone at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "outerCone") {
                    if (!ParseF32(val, rec.light.outerConeAngleRadians)) {
                        SetError(outError, "Invalid light outerCone at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "enabled") {
                    if (!ParseBool(val, rec.light.enabled)) {
                        SetError(outError, "Invalid light enabled at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "castShadows") {
                    if (!ParseBool(val, rec.light.castShadows)) {
                        SetError(outError, "Invalid light castShadows at line " + std::to_string(lineNumber));
                        return false;
                    }
                }
            } else if (section == Section::Camera) {
                auto& rec = records.back();
                if (key == "projection") {
                    u32 rawProj = 0U;
                    if (!ParseU32(val, rawProj) || rawProj > static_cast<u32>(CameraProjection::Orthographic)) {
                        SetError(outError, "Invalid camera projection at line " + std::to_string(lineNumber));
                        return false;
                    }
                    rec.camProjection = static_cast<CameraProjection>(rawProj);
                } else if (key == "fovY") {
                    if (!ParseF32(val, rec.camFovY)) {
                        SetError(outError, "Invalid camera fovY at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "orthoSize") {
                    if (!ParseF32(val, rec.camOrthoSize)) {
                        SetError(outError, "Invalid camera orthoSize at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "nearPlane") {
                    if (!ParseF32(val, rec.camNearPlane)) {
                        SetError(outError, "Invalid camera nearPlane at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "farPlane") {
                    if (!ParseF32(val, rec.camFarPlane)) {
                        SetError(outError, "Invalid camera farPlane at line " + std::to_string(lineNumber));
                        return false;
                    }
                } else if (key == "isPrimary") {
                    if (!ParseBool(val, rec.camIsPrimary)) {
                        SetError(outError, "Invalid camera isPrimary at line " + std::to_string(lineNumber));
                        return false;
                    }
                }
            } else {
                SetError(outError, "Key=value encountered outside any section at line " + std::to_string(lineNumber));
                return false;
            }
        }

        if (!sawVersion) {
            SetError(outError, "Empty or invalid .ixscene content");
            return false;
        }

        // Validate duplicate entity IDs before mutating outScene
        std::unordered_set<i32> seenIds;
        seenIds.reserve(records.size());
        for (const auto& rec : records) {
            if (!seenIds.insert(rec.id).second) {
                SetError(outError, "Duplicate entity id in .ixscene: " + std::to_string(rec.id));
                return false;
            }
        }

        // Rebuild scene cleanly
        outScene.GetRegistry().clear();
        auto& reg = outScene.GetRegistry();

        std::unordered_map<i32, Entity> idToEntity;
        idToEntity.reserve(records.size());

        for (const auto& rec : records) {
            const Entity entity = outScene.CreateEntity(rec.name.c_str());
            auto& tr = reg.get<TransformComponent>(entity);
            tr.local.position = rec.pos;
            tr.local.rotation = rec.rot;
            tr.local.scale    = rec.scale;
            tr.dirty          = true;

            if (rec.hasMesh) {
                auto& mesh = reg.emplace<MeshComponent>(entity, rec.mesh);
                if (!mesh.localBounds.IsValid()) {
                    mesh.localBounds.min = Vec3(-0.5f);
                    mesh.localBounds.max = Vec3(0.5f);
                }
                if (!rec.primitiveKind.empty() && rec.primitiveKind != "none") {
                    parsedMeta.entityPrimitiveKinds.emplace_back(entity, rec.primitiveKind);
                }
            }

            if (rec.hasLight) {
                auto& light = reg.emplace<LightComponent>(entity, rec.light);
                light.Sanitize();
            }

            if (rec.hasCamera) {
                auto& camComp = reg.emplace<CameraComponent>(entity);
                camComp.isPrimary = rec.camIsPrimary;
                const f32 aspect = camComp.camera.GetAspectRatio();
                if (rec.camProjection == CameraProjection::Perspective) {
                    (void)camComp.camera.SetOrthographic(rec.camOrthoSize, aspect, rec.camNearPlane, rec.camFarPlane);
                    (void)camComp.camera.SetPerspective(rec.camFovY, aspect, rec.camNearPlane, rec.camFarPlane);
                } else {
                    (void)camComp.camera.SetPerspective(rec.camFovY, aspect, rec.camNearPlane, rec.camFarPlane);
                    (void)camComp.camera.SetOrthographic(rec.camOrthoSize, aspect, rec.camNearPlane, rec.camFarPlane);
                }
            }

            idToEntity.emplace(rec.id, entity);
        }

        // Establish hierarchy in reverse order so SetParent (which prepends to firstChild) preserves original sibling order
        for (usize rev = records.size(); rev > 0; --rev) {
            const auto& rec = records[rev - 1];
            if (rec.parent >= 0) {
                const auto childIt  = idToEntity.find(rec.id);
                const auto parentIt = idToEntity.find(rec.parent);
                if (childIt != idToEntity.end() && parentIt != idToEntity.end()) {
                    (void)outScene.SetParent(childIt->second, parentIt->second);
                }
            }
        }

        outScene.UpdateWorldTransforms();

        if (outMeta != nullptr) {
            *outMeta = std::move(parsedMeta);
        }
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetError(outError, ex.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error while deserializing .ixscene");
        return false;
    }
}

bool SaveSceneToFile(const std::filesystem::path& path,
                     const Scene& scene,
                     const SceneSerializationMetadata* meta,
                     std::string* outError) noexcept {
    try {
        std::string text;
        if (!SerializeSceneToString(scene, text, meta, outError)) {
            return false;
        }

        if (path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
        }

        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            SetError(outError, "Failed to open .ixscene file for writing: " + path.string());
            return false;
        }
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!ofs.good()) {
            SetError(outError, "Failed while writing .ixscene file: " + path.string());
            return false;
        }
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetError(outError, ex.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error while saving .ixscene file");
        return false;
    }
}

bool LoadSceneFromFile(const std::filesystem::path& path,
                       Scene& outScene,
                       SceneSerializationMetadata* outMeta,
                       std::string* outError) noexcept {
    try {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) {
            SetError(outError, "Failed to open .ixscene file for reading: " + path.string());
            return false;
        }
        std::ostringstream buffer;
        buffer << ifs.rdbuf();
        if (ifs.bad()) {
            SetError(outError, "Failed while reading .ixscene file: " + path.string());
            return false;
        }
        return DeserializeSceneFromString(buffer.str(), outScene, outMeta, outError);
    } catch (const std::exception& ex) {
        SetError(outError, ex.what());
        return false;
    } catch (...) {
        SetError(outError, "Unknown error while loading .ixscene file");
        return false;
    }
}

bool CloneScene(const Scene& source, Scene& destination) noexcept {
    try {
        if (&source == &destination) {
            return true;
        }

        destination.GetRegistry().clear();

        const std::vector<Entity> srcEntities = CollectEntitiesDeterministic(source);
        const auto& srcReg = source.GetRegistry();
        auto&       dstReg = destination.GetRegistry();

        std::unordered_map<Entity, Entity> srcToDst;
        srcToDst.reserve(srcEntities.size());

        for (const Entity srcEnt : srcEntities) {
            const auto& srcTag = srcReg.get<TagComponent>(srcEnt);
            const Entity dstEnt = destination.CreateEntity(srcTag.name);

            const auto& srcTr = srcReg.get<TransformComponent>(srcEnt);
            auto&       dstTr = dstReg.get<TransformComponent>(dstEnt);
            dstTr.local = srcTr.local;
            dstTr.dirty = true;

            if (const auto* srcMesh = srcReg.try_get<MeshComponent>(srcEnt)) {
                dstReg.emplace<MeshComponent>(dstEnt, *srcMesh);
            }
            if (const auto* srcLight = srcReg.try_get<LightComponent>(srcEnt)) {
                dstReg.emplace<LightComponent>(dstEnt, *srcLight);
            }
            if (const auto* srcCam = srcReg.try_get<CameraComponent>(srcEnt)) {
                dstReg.emplace<CameraComponent>(dstEnt, *srcCam);
            }

            srcToDst.emplace(srcEnt, dstEnt);
        }

        // Link parent-child relationships in reverse to preserve sibling order
        for (usize rev = srcEntities.size(); rev > 0; --rev) {
            const Entity srcEnt = srcEntities[rev - 1];
            const auto& srcRel  = srcReg.get<RelationshipComponent>(srcEnt);
            if (srcRel.parent != kNullEntity) {
                const auto childIt  = srcToDst.find(srcEnt);
                const auto parentIt = srcToDst.find(srcRel.parent);
                if (childIt != srcToDst.end() && parentIt != srcToDst.end()) {
                    (void)destination.SetParent(childIt->second, parentIt->second);
                }
            }
        }

        destination.UpdateWorldTransforms();
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace ixion
