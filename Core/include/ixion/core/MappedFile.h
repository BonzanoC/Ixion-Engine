#pragma once

#include "ixion/core/Types.h"

#include <filesystem>
#include <span>
#include <string>

namespace ixion {

class MappedFile {
public:
    MappedFile() = default;
    ~MappedFile() noexcept;

    MappedFile(const MappedFile&)            = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    bool OpenReadOnly(const std::filesystem::path& path,
                      std::string* outError = nullptr) noexcept;
    void Close() noexcept;

    bool                IsOpen() const noexcept { return m_data != nullptr && m_sizeBytes > 0U; }
    const u8*           Data() const noexcept { return m_data; }
    usize               Size() const noexcept { return m_sizeBytes; }
    std::span<const u8> Bytes() const noexcept { return {m_data, m_sizeBytes}; }

private:
    const u8* m_data          = nullptr;
    usize     m_sizeBytes     = 0U;
    void*     m_fileHandle    = nullptr;
    void*     m_mappingHandle = nullptr;
    i64       m_fd            = -1;
};

} // namespace ixion
