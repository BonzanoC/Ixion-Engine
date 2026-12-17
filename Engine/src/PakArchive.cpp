#include "ixion/engine/PakArchive.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>

namespace ixion {
namespace {

constexpr u64 AlignUpU64(u64 value, u64 alignment) noexcept {
    return (value + alignment - 1ULL) & ~(alignment - 1ULL);
}

std::string NormalizeLogicalPath(std::string_view path) {
    std::string out(path);
    for (char& ch : out) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    return out;
}

bool CheckSpanRange(usize totalSize, u64 offset, u64 length) noexcept {
    const u64 total = static_cast<u64>(totalSize);
    return offset <= total && length <= (total - offset);
}

void SetErr(std::string* outError, std::string_view msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = std::string(msg);
        } catch (...) {
        }
    }
}

} // namespace

// --- PakWriter ---

void PakWriter::Clear() noexcept {
    m_entries.clear();
}

bool PakWriter::AddEntry(std::string_view logicalPath,
                         IxPakAssetType assetType,
                         std::span<const u8> bytes,
                         u32 flags) noexcept {
    try {
        if (logicalPath.empty()) {
            return false;
        }
        std::string normalized = NormalizeLogicalPath(logicalPath);
        const u64   newHash    = HashPakPath(normalized);

        // Replace existing entry if duplicate logical path is added
        for (PendingEntry& existing : m_entries) {
            if (existing.logicalPath == normalized || HashPakPath(existing.logicalPath) == newHash) {
                existing.logicalPath = std::move(normalized);
                existing.assetType   = assetType;
                existing.flags       = flags;
                existing.payload.assign(bytes.begin(), bytes.end());
                return true;
            }
        }

        PendingEntry entry{};
        entry.logicalPath = std::move(normalized);
        entry.assetType   = assetType;
        entry.flags       = flags;
        entry.payload.assign(bytes.begin(), bytes.end());
        m_entries.push_back(std::move(entry));
        return true;
    } catch (...) {
        return false;
    }
}

bool PakWriter::WriteToFile(const std::filesystem::path& path,
                            std::string* outError) const noexcept {
    try {
        if (path.empty()) {
            SetErr(outError, "PakWriter::WriteToFile rejected empty path.");
            return false;
        }

        if (path.has_parent_path()) {
            std::error_code ec{};
            std::filesystem::create_directories(path.parent_path(), ec);
        }

        const u32 entryCount = static_cast<u32>(m_entries.size());
        std::vector<IxPakEntry> table(entryCount);
        std::string             stringTable{};

        // Layout:
        //   [0 .. sizeof(IxPakHeader))               IxPakHeader (32 B)
        //   [16-byte aligned payloads ...]           Entry payloads
        //   [tableOffset .. stringTableOffset)       IxPakEntry[entryCount]
        //   [stringTableOffset .. EOF)               UTF-8 logical path strings
        u64 cursor = static_cast<u64>(sizeof(IxPakHeader));
        for (u32 i = 0U; i < entryCount; ++i) {
            const PendingEntry& src = m_entries[i];
            cursor = AlignUpU64(cursor, static_cast<u64>(kIxPakDataAlignment));

            IxPakEntry& dst = table[i];
            dst.pathHash    = HashPakPath(src.logicalPath);
            dst.dataOffset  = cursor;
            dst.dataSize    = static_cast<u64>(src.payload.size());
            dst.pathOffset  = static_cast<u32>(stringTable.size());
            dst.pathLength  = static_cast<u32>(src.logicalPath.size());
            dst.assetType   = static_cast<u32>(src.assetType);
            dst.flags       = src.flags;

            stringTable.append(src.logicalPath);
            stringTable.push_back('\0');

            cursor += dst.dataSize;
        }

        const u64 tableOffset       = AlignUpU64(cursor, 8ULL);
        const u64 stringTableOffset = tableOffset + static_cast<u64>(entryCount) * static_cast<u64>(sizeof(IxPakEntry));

        IxPakHeader header{};
        header.magic             = kIxPakMagic;
        header.version           = kIxPakFormatVersion;
        header.entryCount        = entryCount;
        header.flags             = 0U;
        header.tableOffset       = tableOffset;
        header.stringTableOffset = stringTableOffset;

        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            SetErr(outError, "Failed to open .pak file for writing: " + path.string());
            return false;
        }

        constexpr u8 kZeroPad[kIxPakDataAlignment]{};
        auto writePadding = [&ofs, &kZeroPad](u64 padBytes) {
            while (padBytes > 0ULL) {
                const u64 chunk = std::min<u64>(padBytes, kIxPakDataAlignment);
                ofs.write(reinterpret_cast<const char*>(kZeroPad), static_cast<std::streamsize>(chunk));
                padBytes -= chunk;
            }
        };

        ofs.write(reinterpret_cast<const char*>(&header), static_cast<std::streamsize>(sizeof(header)));
        u64 written = static_cast<u64>(sizeof(header));

        for (u32 i = 0U; i < entryCount; ++i) {
            const IxPakEntry&   meta = table[i];
            const PendingEntry& src  = m_entries[i];
            if (meta.dataOffset > written) {
                writePadding(meta.dataOffset - written);
                written = meta.dataOffset;
            }
            if (!src.payload.empty()) {
                ofs.write(reinterpret_cast<const char*>(src.payload.data()),
                          static_cast<std::streamsize>(src.payload.size()));
                written += static_cast<u64>(src.payload.size());
            }
        }

        if (tableOffset > written) {
            writePadding(tableOffset - written);
            written = tableOffset;
        }

        if (!table.empty()) {
            const usize tableBytes = table.size() * sizeof(IxPakEntry);
            ofs.write(reinterpret_cast<const char*>(table.data()), static_cast<std::streamsize>(tableBytes));
            written += static_cast<u64>(tableBytes);
        }

        if (!stringTable.empty()) {
            ofs.write(stringTable.data(), static_cast<std::streamsize>(stringTable.size()));
            written += static_cast<u64>(stringTable.size());
        }
        (void)written;

        if (!ofs.good()) {
            SetErr(outError, "I/O error while writing .pak file: " + path.string());
            return false;
        }

        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error while writing .pak file.");
        return false;
    }
}

bool PakWriter::BuildMeshBlob(const MeshData& mesh,
                              std::vector<u8>& outBlob,
                              std::string* outError) noexcept {
    try {
        outBlob.clear();
        if (!mesh.IsValid()) {
            SetErr(outError, "PakWriter::BuildMeshBlob rejected empty or invalid MeshData.");
            return false;
        }

        const usize vertexBytes = mesh.vertices.size() * sizeof(Vertex3D);
        const usize indexBytes  = mesh.indices.size() * sizeof(u32);
        const usize totalBytes  = sizeof(IxMeshHeader) + vertexBytes + indexBytes;

        IxMeshHeader header{};
        header.magic        = kIxMeshMagic;
        header.version      = kIxPakFormatVersion;
        header.vertexCount  = static_cast<u32>(mesh.vertices.size());
        header.indexCount   = static_cast<u32>(mesh.indices.size());
        header.vertexStride = static_cast<u32>(sizeof(Vertex3D));
        header.indexType    = 0U; // u32
        if (mesh.localBounds.IsValid()) {
            header.boundsMin[0] = mesh.localBounds.min.x;
            header.boundsMin[1] = mesh.localBounds.min.y;
            header.boundsMin[2] = mesh.localBounds.min.z;
            header.boundsMax[0] = mesh.localBounds.max.x;
            header.boundsMax[1] = mesh.localBounds.max.y;
            header.boundsMax[2] = mesh.localBounds.max.z;
        }

        outBlob.resize(totalBytes);
        std::memcpy(outBlob.data(), &header, sizeof(IxMeshHeader));
        std::memcpy(outBlob.data() + sizeof(IxMeshHeader), mesh.vertices.data(), vertexBytes);
        std::memcpy(outBlob.data() + sizeof(IxMeshHeader) + vertexBytes, mesh.indices.data(), indexBytes);

        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        SetErr(outError, "Unknown error building .ixmesh blob.");
        return false;
    }
}

// --- PakArchive ---

bool PakArchive::Open(const std::filesystem::path& path,
                      std::string* outError) noexcept {
    try {
        Close();

        if (!m_mappedFile.OpenReadOnly(path, outError)) {
            return false;
        }

        const std::span<const u8> fileBytes = m_mappedFile.Bytes();
        if (fileBytes.size() < sizeof(IxPakHeader)) {
            Close();
            SetErr(outError, "Corrupt .pak file: smaller than IxPakHeader.");
            return false;
        }

        IxPakHeader header{};
        std::memcpy(&header, fileBytes.data(), sizeof(IxPakHeader));
        if (header.magic != kIxPakMagic) {
            Close();
            SetErr(outError, "Invalid .pak magic number.");
            return false;
        }
        if (header.version != kIxPakFormatVersion) {
            Close();
            SetErr(outError, "Unsupported .pak format version.");
            return false;
        }

        const u64 maxEntries = static_cast<u64>(fileBytes.size()) / static_cast<u64>(sizeof(IxPakEntry));
        if (static_cast<u64>(header.entryCount) > maxEntries) {
            Close();
            SetErr(outError, "Corrupt .pak entryCount exceeds file size.");
            return false;
        }

        const u64 tableBytes = static_cast<u64>(header.entryCount) * static_cast<u64>(sizeof(IxPakEntry));
        if (!CheckSpanRange(fileBytes.size(), header.tableOffset, tableBytes) ||
            header.stringTableOffset > static_cast<u64>(fileBytes.size())) {
            Close();
            SetErr(outError, "Corrupt .pak table or string table offset out of range.");
            return false;
        }

        m_entries.resize(header.entryCount);
        if (header.entryCount > 0U) {
            std::memcpy(m_entries.data(),
                        fileBytes.data() + static_cast<usize>(header.tableOffset),
                        static_cast<usize>(tableBytes));
        }

        // Upfront bounds validation for every entry so subsequent lookups are 100% safe
        for (const IxPakEntry& entry : m_entries) {
            if (!CheckSpanRange(fileBytes.size(), entry.dataOffset, entry.dataSize)) {
                Close();
                SetErr(outError, "Corrupt .pak entry payload range out of bounds.");
                return false;
            }
            const u64 absPathOffset = header.stringTableOffset + static_cast<u64>(entry.pathOffset);
            if (absPathOffset < header.stringTableOffset ||
                !CheckSpanRange(fileBytes.size(), absPathOffset, static_cast<u64>(entry.pathLength))) {
                Close();
                SetErr(outError, "Corrupt .pak entry path range out of bounds.");
                return false;
            }
        }

        m_stringTableOffset = header.stringTableOffset;
        if (outError != nullptr) {
            outError->clear();
        }
        return true;
    } catch (const std::exception& ex) {
        Close();
        SetErr(outError, ex.what());
        return false;
    } catch (...) {
        Close();
        SetErr(outError, "Unknown error opening .pak archive.");
        return false;
    }
}

void PakArchive::Close() noexcept {
    m_entries.clear();
    m_stringTableOffset = 0ULL;
    m_mappedFile.Close();
}

bool PakArchive::GetEntry(u32 index, PakEntryView& outView) const noexcept {
    outView = {};
    if (!IsOpen() || index >= m_entries.size()) {
        return false;
    }

    const IxPakEntry&         e         = m_entries[index];
    const std::span<const u8> fileBytes = m_mappedFile.Bytes();
    const usize               pathOff   = static_cast<usize>(m_stringTableOffset + static_cast<u64>(e.pathOffset));
    const usize               dataOff   = static_cast<usize>(e.dataOffset);
    const usize               dataSz    = static_cast<usize>(e.dataSize);

    outView.logicalPath = std::string_view(
        reinterpret_cast<const char*>(fileBytes.data() + pathOff),
        static_cast<usize>(e.pathLength));
    outView.assetType   = static_cast<IxPakAssetType>(e.assetType);
    outView.flags       = e.flags;
    outView.bytes       = fileBytes.subspan(dataOff, dataSz);
    return true;
}

bool PakArchive::FindEntry(std::string_view logicalPath, PakEntryView& outView) const noexcept {
    outView = {};
    if (!IsOpen() || logicalPath.empty()) {
        return false;
    }

    const u64 targetHash = HashPakPath(logicalPath);
    for (u32 i = 0U; i < static_cast<u32>(m_entries.size()); ++i) {
        if (m_entries[i].pathHash != targetHash) {
            continue;
        }
        PakEntryView candidate{};
        if (!GetEntry(i, candidate)) {
            continue;
        }
        if (candidate.logicalPath.size() == logicalPath.size()) {
            bool match = true;
            for (usize c = 0U; c < logicalPath.size(); ++c) {
                const char a = (candidate.logicalPath[c] == '\\') ? '/' : candidate.logicalPath[c];
                const char b = (logicalPath[c] == '\\') ? '/' : logicalPath[c];
                if (a != b) {
                    match = false;
                    break;
                }
            }
            if (match) {
                outView = candidate;
                return true;
            }
        }
    }
    return false;
}

bool PakArchive::ParseMeshView(std::span<const u8> blob, BakedMeshView& outMesh) noexcept {
    outMesh = {};
    if (blob.size() < sizeof(IxMeshHeader)) {
        return false;
    }

    IxMeshHeader header{};
    std::memcpy(&header, blob.data(), sizeof(IxMeshHeader));
    if (header.magic != kIxMeshMagic || header.version != kIxPakFormatVersion) {
        return false;
    }
    if (header.vertexCount == 0U || header.indexCount == 0U ||
        header.vertexStride != sizeof(Vertex3D) || header.indexType != 0U) {
        return false;
    }

    const u64 maxVerts = static_cast<u64>(blob.size()) / static_cast<u64>(sizeof(Vertex3D));
    const u64 maxIdxs  = static_cast<u64>(blob.size()) / static_cast<u64>(sizeof(u32));
    if (static_cast<u64>(header.vertexCount) > maxVerts ||
        static_cast<u64>(header.indexCount) > maxIdxs) {
        return false;
    }

    const u64 vertexOffset = static_cast<u64>(sizeof(IxMeshHeader));
    const u64 vertexBytes  = static_cast<u64>(header.vertexCount) * static_cast<u64>(sizeof(Vertex3D));
    const u64 indexOffset  = vertexOffset + vertexBytes;
    const u64 indexBytes   = static_cast<u64>(header.indexCount) * static_cast<u64>(sizeof(u32));

    if (!CheckSpanRange(blob.size(), vertexOffset, vertexBytes) ||
        !CheckSpanRange(blob.size(), indexOffset, indexBytes)) {
        return false;
    }

    const u8* vertPtr = blob.data() + static_cast<usize>(vertexOffset);
    const u8* idxPtr  = blob.data() + static_cast<usize>(indexOffset);

    // Ensure proper alignment for zero-copy typed spans (always true for 16-byte-aligned .pak mmap payloads)
    if ((reinterpret_cast<uintptr_t>(vertPtr) % alignof(Vertex3D)) != 0U ||
        (reinterpret_cast<uintptr_t>(idxPtr) % alignof(u32)) != 0U) {
        return false;
    }

    outMesh.vertices        = std::span<const Vertex3D>(reinterpret_cast<const Vertex3D*>(vertPtr), header.vertexCount);
    outMesh.indices         = std::span<const u32>(reinterpret_cast<const u32*>(idxPtr), header.indexCount);
    outMesh.localBounds.min = Vec3{header.boundsMin[0], header.boundsMin[1], header.boundsMin[2]};
    outMesh.localBounds.max = Vec3{header.boundsMax[0], header.boundsMax[1], header.boundsMax[2]};
    return true;
}

bool PakArchive::ParseTextureView(std::span<const u8> blob, BakedTextureView& outTex) noexcept {
    outTex = {};
    if (blob.size() < sizeof(IxTexHeader)) {
        return false;
    }

    IxTexHeader header{};
    std::memcpy(&header, blob.data(), sizeof(IxTexHeader));
    if (header.magic != kIxTexMagic || header.version != kIxPakFormatVersion) {
        return false;
    }
    if (header.width == 0U || header.height == 0U ||
        header.mipCount == 0U || header.mipCount > kMaxBakedTextureMips) {
        return false;
    }
    if (header.pixelFormat == static_cast<u32>(IxTexPixelFormat::Unknown) ||
        header.pixelFormat > static_cast<u32>(IxTexPixelFormat::ASTC_8x8_UNORM)) {
        return false;
    }

    const u64 mipTableOffset = static_cast<u64>(sizeof(IxTexHeader));
    const u64 mipTableBytes  = static_cast<u64>(header.mipCount) * static_cast<u64>(sizeof(IxTexMipDesc));
    if (!CheckSpanRange(blob.size(), mipTableOffset, mipTableBytes)) {
        return false;
    }

    outTex.width       = header.width;
    outTex.height      = header.height;
    outTex.pixelFormat = static_cast<IxTexPixelFormat>(header.pixelFormat);
    outTex.flags       = header.flags;
    outTex.mipCount    = header.mipCount;

    for (u32 m = 0U; m < header.mipCount; ++m) {
        IxTexMipDesc mipDesc{};
        const usize  descOff = static_cast<usize>(mipTableOffset) + static_cast<usize>(m) * sizeof(IxTexMipDesc);
        std::memcpy(&mipDesc, blob.data() + descOff, sizeof(IxTexMipDesc));

        if (mipDesc.width == 0U || mipDesc.height == 0U || mipDesc.dataSize == 0U) {
            outTex = {};
            return false;
        }
        if (!CheckSpanRange(blob.size(), static_cast<u64>(mipDesc.dataOffset), static_cast<u64>(mipDesc.dataSize))) {
            outTex = {};
            return false;
        }

        outTex.mips[m].width  = mipDesc.width;
        outTex.mips[m].height = mipDesc.height;
        outTex.mips[m].bytes  = blob.subspan(static_cast<usize>(mipDesc.dataOffset),
                                             static_cast<usize>(mipDesc.dataSize));
    }

    return true;
}

bool PakArchive::ReadMeshView(std::string_view logicalPath, BakedMeshView& outMesh) const noexcept {
    PakEntryView entry{};
    if (!FindEntry(logicalPath, entry) || entry.assetType != IxPakAssetType::Mesh) {
        outMesh = {};
        return false;
    }
    return ParseMeshView(entry.bytes, outMesh);
}

bool PakArchive::ReadTextureView(std::string_view logicalPath, BakedTextureView& outTex) const noexcept {
    PakEntryView entry{};
    if (!FindEntry(logicalPath, entry) || entry.assetType != IxPakAssetType::Texture) {
        outTex = {};
        return false;
    }
    return ParseTextureView(entry.bytes, outTex);
}

u32 ComputeMipSkipForTier(const BakedTextureView& tex, const TierPolicy& policy) noexcept {
    if (tex.mipCount <= 1U) {
        return 0U;
    }

    u32 firstMip = 0U;
    if (policy.maxTextureDimension > 0U) {
        while ((firstMip + 1U) < tex.mipCount) {
            const u32 dim = std::max(tex.mips[firstMip].width, tex.mips[firstMip].height);
            if (dim <= policy.maxTextureDimension) {
                break;
            }
            ++firstMip;
        }
    }

    const u32 maxAllowed = tex.mipCount - 1U;
    if (policy.textureMipSkip >= maxAllowed - firstMip) {
        return maxAllowed;
    }
    return firstMip + policy.textureMipSkip;
}

} // namespace ixion
