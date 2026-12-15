#pragma once

#include "ixion/core/Types.h"
#include <bit>
#include <cstddef>
#include <new>

namespace ixion {

constexpr bool IsPowerOfTwo(usize value) noexcept {
    return std::has_single_bit(value);
}

constexpr uptr AlignForwardAddress(uptr address, usize alignment) noexcept {
    const usize mask = alignment - 1;
    return (address + mask) & ~mask;
}

inline usize AlignForwardAdjustment(const void* ptr, usize alignment) noexcept {
    const uptr address = reinterpret_cast<uptr>(ptr);
    const uptr aligned = AlignForwardAddress(address, alignment);
    return static_cast<usize>(aligned - address);
}

inline void* AllocateAlignedBacking(usize size, usize alignment) noexcept {
    if (size == 0 || !IsPowerOfTwo(alignment)) {
        return nullptr;
    }
    return ::operator new(size, std::align_val_t{alignment}, std::nothrow);
}

inline void FreeAlignedBacking(void* ptr, usize alignment) noexcept {
    if (ptr != nullptr) {
        ::operator delete(ptr, std::align_val_t{alignment});
    }
}

class IAllocator {
public:
    virtual ~IAllocator() = default;

    virtual void* Allocate(usize size, usize alignment = alignof(std::max_align_t)) noexcept = 0;
    virtual void  Deallocate(void* ptr) noexcept = 0;
    virtual void  Reset() noexcept = 0;

    virtual usize GetUsedBytes() const noexcept = 0;
    virtual usize GetCapacityBytes() const noexcept = 0;
};

} // namespace ixion