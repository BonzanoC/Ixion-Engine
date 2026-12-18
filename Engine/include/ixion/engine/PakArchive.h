#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/Capabilities.h"
#include "ixion/core/MappedFile.h"
#include "ixion/core/Types.h"
#include "ixion/engine/MeshData.h"
#include "ixion/engine/MeshletData.h"
#include "ixion/engine/PakFormat.h"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ixion {

struct PakEntryView {
    std::string_view    logicalPath{};
    IxPakAssetType      assetType = IxPakAssetType::Raw;
    u32                 flags     = 0U;
    std::span<const u8> bytes{};
};

struct BakedMeshView {
    std::span<const Vertex3D>          vertices{};
    std::span<const u32>               indices{};
    AABB                               localBounds{};
    u32                                formatVersion = kIxMeshFormatVersionV1;
    Vec4                               boundingSphere{0.0f, 0.0f, 0.0f, 0.0f};
    std::span<const MeshLodLevel>      lods{};
    std::span<const MeshletDescriptor> meshlets{};
    std::span<const u32>               meshletVertices{};
    std::span<const u8>                meshletTriangles{};

    bool IsValid() const noexcept {
        return !vertices.empty() && !indices.empty();
    }

    bool HasMeshletsAndLods() const noexcept {
        return formatVersion >= kIxMeshFormatVersionV2 && !lods.empty() && !meshlets.empty();
    }
};

struct BakedTextureMipView {
    u32                 width  = 0U;
    u32                 height = 0U;
    std::span<const u8> bytes{};
};

struct BakedTextureView {
    u32                                               width       = 0U;
    u32                                               height      = 0U;
    IxTexPixelFormat                                  pixelFormat = IxTexPixelFormat::Unknown;
    u32                                               flags       = 0U;
    std::array<BakedTextureMipView, kMaxBakedTextureMips> mips{};
    u32                                               mipCount    = 0U;

    bool IsValid() const noexcept {
        return width > 0U && height > 0U &&
               mipCount > 0U && mipCount <= kMaxBakedTextureMips &&
               pixelFormat != IxTexPixelFormat::Unknown;
    }
};

class PakWriter {
public:
    PakWriter() = default;

    void Clear() noexcept;
    bool AddEntry(std::string_view logicalPath,
                  IxPakAssetType assetType,
                  std::span<const u8> bytes,
                  u32 flags = 0U) noexcept;

    bool WriteToFile(const std::filesystem::path& path,
                     std::string* outError = nullptr) const noexcept;

    u32 GetEntryCount() const noexcept { return static_cast<u32>(m_entries.size()); }

    static bool BuildMeshBlob(const MeshData& mesh,
                              std::vector<u8>& outBlob,
                              std::string* outError = nullptr) noexcept;

    static bool BuildOptimizedMeshBlob(const OptimizedMeshData& mesh,
                                       std::vector<u8>& outBlob,
                                       std::string* outError = nullptr) noexcept;

private:
    struct PendingEntry {
        std::string     logicalPath{};
        IxPakAssetType  assetType = IxPakAssetType::Raw;
        u32             flags     = 0U;
        std::vector<u8> payload{};
    };

    std::vector<PendingEntry> m_entries{};
};

class PakArchive {
public:
    PakArchive() = default;
    ~PakArchive() noexcept = default;

    PakArchive(const PakArchive&)            = delete;
    PakArchive& operator=(const PakArchive&) = delete;

    PakArchive(PakArchive&&) noexcept            = default;
    PakArchive& operator=(PakArchive&&) noexcept = default;

    bool Open(const std::filesystem::path& path,
              std::string* outError = nullptr) noexcept;
    void Close() noexcept;

    bool IsOpen() const noexcept { return m_mappedFile.IsOpen(); }
    u32  GetEntryCount() const noexcept { return static_cast<u32>(m_entries.size()); }

    bool GetEntry(u32 index, PakEntryView& outView) const noexcept;
    bool FindEntry(std::string_view logicalPath, PakEntryView& outView) const noexcept;

    bool ReadMeshView(std::string_view logicalPath, BakedMeshView& outMesh) const noexcept;
    bool ReadTextureView(std::string_view logicalPath, BakedTextureView& outTex) const noexcept;

    static bool ParseMeshView(std::span<const u8> blob, BakedMeshView& outMesh) noexcept;
    static bool ParseTextureView(std::span<const u8> blob, BakedTextureView& outTex) noexcept;

private:
    MappedFile              m_mappedFile{};
    std::vector<IxPakEntry> m_entries{};
    u64                     m_stringTableOffset = 0ULL;
};

u32 ComputeMipSkipForTier(const BakedTextureView& tex, const TierPolicy& policy) noexcept;

} // namespace ixion
