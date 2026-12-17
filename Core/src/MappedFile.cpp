#include "ixion/core/MappedFile.h"

#include <limits>
#include <utility>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/mman.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace ixion {
namespace {

void SetErr(std::string* outError, const char* msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = msg;
        } catch (...) {
        }
    }
}

void SetErrStr(std::string* outError, const std::string& msg) noexcept {
    if (outError != nullptr) {
        try {
            *outError = msg;
        } catch (...) {
        }
    }
}

} // namespace

MappedFile::~MappedFile() noexcept {
    Close();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : m_data(std::exchange(other.m_data, nullptr))
    , m_sizeBytes(std::exchange(other.m_sizeBytes, 0U))
    , m_fileHandle(std::exchange(other.m_fileHandle, nullptr))
    , m_mappingHandle(std::exchange(other.m_mappingHandle, nullptr))
    , m_fd(std::exchange(other.m_fd, -1)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        Close();
        m_data          = std::exchange(other.m_data, nullptr);
        m_sizeBytes     = std::exchange(other.m_sizeBytes, 0U);
        m_fileHandle    = std::exchange(other.m_fileHandle, nullptr);
        m_mappingHandle = std::exchange(other.m_mappingHandle, nullptr);
        m_fd            = std::exchange(other.m_fd, -1);
    }
    return *this;
}

bool MappedFile::OpenReadOnly(const std::filesystem::path& path,
                              std::string* outError) noexcept {
    try {
        Close();

        if (path.empty()) {
            SetErr(outError, "MappedFile::OpenReadOnly rejected empty path.");
            return false;
        }

#if defined(_WIN32)
        const HANDLE hFile = ::CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            SetErrStr(outError, "Failed to open file for read-only mapping: " + path.string());
            return false;
        }

        LARGE_INTEGER fileSize{};
        if (!::GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0) {
            ::CloseHandle(hFile);
            SetErrStr(outError, "File is empty (0 bytes) or unreadable for mapping: " + path.string());
            return false;
        }

        if (static_cast<u64>(fileSize.QuadPart) > static_cast<u64>(std::numeric_limits<usize>::max())) {
            ::CloseHandle(hFile);
            SetErrStr(outError, "File exceeds addressable memory size: " + path.string());
            return false;
        }

        const HANDLE hMap = ::CreateFileMappingW(
            hFile,
            nullptr,
            PAGE_READONLY,
            0,
            0,
            nullptr);
        if (hMap == nullptr) {
            ::CloseHandle(hFile);
            SetErrStr(outError, "CreateFileMappingW failed for: " + path.string());
            return false;
        }

        const void* view = ::MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr) {
            ::CloseHandle(hMap);
            ::CloseHandle(hFile);
            SetErrStr(outError, "MapViewOfFile failed for: " + path.string());
            return false;
        }

        m_data          = static_cast<const u8*>(view);
        m_sizeBytes     = static_cast<usize>(fileSize.QuadPart);
        m_fileHandle    = static_cast<void*>(hFile);
        m_mappingHandle = static_cast<void*>(hMap);
        m_fd            = -1;
#else
        const std::string nativePath = path.string();
        const int fd = ::open(nativePath.c_str(), O_RDONLY);
        if (fd < 0) {
            SetErrStr(outError, "Failed to open file for read-only mapping: " + nativePath);
            return false;
        }

        struct stat st{};
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            ::close(fd);
            SetErrStr(outError, "File is empty (0 bytes), non-regular, or unreadable: " + nativePath);
            return false;
        }

        const usize mappedSize = static_cast<usize>(st.st_size);
        void* view = ::mmap(nullptr, mappedSize, PROT_READ, MAP_PRIVATE, fd, 0);
        if (view == MAP_FAILED || view == nullptr) {
            ::close(fd);
            SetErrStr(outError, "mmap failed for: " + nativePath);
            return false;
        }

        m_data          = static_cast<const u8*>(view);
        m_sizeBytes     = mappedSize;
        m_fileHandle    = nullptr;
        m_mappingHandle = nullptr;
        m_fd            = static_cast<i64>(fd);
#endif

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
        SetErr(outError, "Unexpected exception in MappedFile::OpenReadOnly.");
        return false;
    }
}

void MappedFile::Close() noexcept {
#if defined(_WIN32)
    if (m_data != nullptr) {
        (void)::UnmapViewOfFile(m_data);
        m_data = nullptr;
    }
    if (m_mappingHandle != nullptr) {
        (void)::CloseHandle(static_cast<HANDLE>(m_mappingHandle));
        m_mappingHandle = nullptr;
    }
    if (m_fileHandle != nullptr) {
        (void)::CloseHandle(static_cast<HANDLE>(m_fileHandle));
        m_fileHandle = nullptr;
    }
#else
    if (m_data != nullptr && m_sizeBytes > 0U) {
        (void)::munmap(const_cast<u8*>(m_data), m_sizeBytes);
        m_data = nullptr;
    }
    if (m_fd >= 0) {
        (void)::close(static_cast<int>(m_fd));
        m_fd = -1;
    }
#endif
    m_sizeBytes = 0U;
}

} // namespace ixion
