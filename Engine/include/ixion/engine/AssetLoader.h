#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/Transform.h"
#include "ixion/core/Types.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/Scene.h"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace ixion {

struct GltfTextureAsset {
    std::string name{};
    std::string uriPath{};
    ImageData   embeddedImage{};
    bool        isEmbedded = false;
};

struct GltfMaterialAsset {
    MaterialData material{};
    i32          baseColorTextureIndex         = -1;
    i32          normalTextureIndex            = -1;
    i32          metallicRoughnessTextureIndex = -1;
    i32          emissiveTextureIndex          = -1;
    i32          occlusionTextureIndex         = -1;
};

struct GltfPrimitiveAsset {
    MeshData mesh{};
    i32      materialIndex = -1;
};

struct GltfNodeAsset {
    std::string      name{};
    Transform        localTransform{};
    i32              parentIndex = -1;
    std::vector<u32> primitiveIndices{};
};

struct GltfSceneData {
    std::string                     name{};
    std::vector<GltfTextureAsset>   textures{};
    std::vector<GltfMaterialAsset>  materials{};
    std::vector<GltfPrimitiveAsset> primitives{};
    std::vector<GltfNodeAsset>      nodes{};
    AABB                            sceneBounds{};

    bool IsValid() const noexcept {
        return !primitives.empty() && !nodes.empty();
    }
};

bool LoadImageFromFile(const std::filesystem::path& path,
                       ImageData& outImage,
                       std::string* outError = nullptr) noexcept;

bool LoadImageFromMemory(std::span<const u8> encodedBytes,
                         ImageData& outImage,
                         std::string* outError = nullptr) noexcept;

bool LoadHdrImageFromFile(const std::filesystem::path& path,
                          HdrImageData& outImage,
                          std::string* outError = nullptr) noexcept;

bool LoadHdrImageFromMemory(std::span<const u8> encodedBytes,
                            HdrImageData& outImage,
                            std::string* outError = nullptr) noexcept;

bool LoadGltfMeshFromFile(const std::filesystem::path& path,
                          MeshData& outMesh,
                          std::string* outError = nullptr,
                          MaterialData* outMaterial = nullptr) noexcept;

bool LoadGltfMeshFromMemory(std::span<const u8> gltfBytes,
                            const std::filesystem::path& baseDir,
                            MeshData& outMesh,
                            std::string* outError = nullptr,
                            MaterialData* outMaterial = nullptr) noexcept;

bool LoadGltfSceneFromFile(const std::filesystem::path& path,
                           GltfSceneData& outScene,
                           std::string* outError = nullptr) noexcept;

bool LoadGltfSceneFromMemory(std::span<const u8> gltfBytes,
                             const std::filesystem::path& baseDir,
                             GltfSceneData& outScene,
                             std::string* outError = nullptr) noexcept;

bool PopulateSceneFromGltf(const GltfSceneData& gltfScene,
                           Scene& outScene,
                           std::vector<Entity>* outCreatedEntities = nullptr) noexcept;

} // namespace ixion
