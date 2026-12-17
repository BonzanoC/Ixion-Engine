#pragma once

#include "ixion/engine/Material.h"
#include "ixion/engine/Scene.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ixion {

struct SerializedMaterialEntry {
    u32               materialAssetId = 0U;
    std::string       name{"Material"};
    Vec4              baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    f32               metallicFactor    = 0.0f;
    f32               roughnessFactor   = 0.5f;
    Vec3              emissiveFactor{0.0f, 0.0f, 0.0f};
    f32               occlusionStrength = 1.0f;
    MaterialAlphaMode alphaMode         = MaterialAlphaMode::Opaque;
    f32               alphaCutoff       = 0.5f;
    bool              doubleSided       = false;
    std::string       proceduralTexture{"none"}; // "none" | "checkerboard"
};

struct SceneSerializationMetadata {
    std::string sourceGltf{};
    std::string environmentHdr{};
    std::string proceduralPreset{"none"};

    // Optional mapping used during save: meshAssetId -> primitiveKind ("none"|"cube"|"sphere"|"plane")
    std::vector<std::pair<u32, std::string>>    meshPrimitiveKinds{};
    // Optional per-entity primitiveKind populated on load (and consulted on save)
    std::vector<std::pair<Entity, std::string>> entityPrimitiveKinds{};
    // Optional active material table (sections [material.<id>]) for procedural/live-edited scenes
    std::vector<SerializedMaterialEntry>        materials{};

    std::string_view               FindMeshPrimitiveKind(u32 meshAssetId) const noexcept;
    std::string_view               FindEntityPrimitiveKind(Entity entity) const noexcept;
    const SerializedMaterialEntry* FindMaterial(u32 materialAssetId) const noexcept;
};

bool SerializeSceneToString(const Scene& scene,
                            std::string& outText,
                            const SceneSerializationMetadata* meta = nullptr,
                            std::string* outError = nullptr) noexcept;

bool DeserializeSceneFromString(std::string_view text,
                                Scene& outScene,
                                SceneSerializationMetadata* outMeta = nullptr,
                                std::string* outError = nullptr) noexcept;

bool SaveSceneToFile(const std::filesystem::path& path,
                     const Scene& scene,
                     const SceneSerializationMetadata* meta = nullptr,
                     std::string* outError = nullptr) noexcept;

bool LoadSceneFromFile(const std::filesystem::path& path,
                       Scene& outScene,
                       SceneSerializationMetadata* outMeta = nullptr,
                       std::string* outError = nullptr) noexcept;

bool CloneScene(const Scene& source, Scene& destination) noexcept;

} // namespace ixion
