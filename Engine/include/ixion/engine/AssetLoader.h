#pragma once

#include "ixion/core/Types.h"
#include "ixion/engine/Material.h"
#include "ixion/engine/MeshData.h"

#include <filesystem>
#include <span>
#include <string>

namespace ixion {

bool LoadImageFromFile(const std::filesystem::path& path,
                       ImageData& outImage,
                       std::string* outError = nullptr) noexcept;

bool LoadImageFromMemory(std::span<const u8> encodedBytes,
                         ImageData& outImage,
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

} // namespace ixion
