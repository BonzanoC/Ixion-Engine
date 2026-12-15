#pragma once

#include "ixion/core/Allocator.h"
#include "ixion/core/Types.h"

#include <array>
#include <atomic>
#include <type_traits>

namespace ixion {

#if defined(_MSC_VER)
    #pragma warning(push)
    #pragma warning(disable : 4324) // intentional cache-line padding via alignas(64)
#endif

template <typename T, usize Capacity>
class SpscRingBuffer {
    static_assert(Capacity >= 2 && IsPowerOfTwo(Capacity),
                  "SpscRingBuffer Capacity must be a power of two >= 2");
    static_assert(std::is_trivially_copyable_v<T>,
                  "SpscRingBuffer requires trivially copyable elements for lock-free determinism");

public:
    SpscRingBuffer() = default;

    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    bool TryPush(const T& item) noexcept {
        const usize write = m_writeIndex.load(std::memory_order_relaxed);
        const usize read  = m_readIndex.load(std::memory_order_acquire);

        if ((write - read) >= Capacity) {
            return false; // Full
        }

        m_storage[write & kMask] = item;
        m_writeIndex.store(write + 1, std::memory_order_release);
        return true;
    }

    bool TryPop(T& outItem) noexcept {
        const usize read  = m_readIndex.load(std::memory_order_relaxed);
        const usize write = m_writeIndex.load(std::memory_order_acquire);

        if (read == write) {
            return false; // Empty
        }

        outItem = m_storage[read & kMask];
        m_readIndex.store(read + 1, std::memory_order_release);
        return true;
    }

    usize SizeApprox() const noexcept {
        const usize write = m_writeIndex.load(std::memory_order_acquire);
        const usize read  = m_readIndex.load(std::memory_order_acquire);
        return write - read;
    }

    bool IsEmptyApprox() const noexcept {
        return SizeApprox() == 0;
    }

    static constexpr usize GetCapacity() noexcept {
        return Capacity;
    }

    // Call only when producer and consumer threads are quiescent.
    void ResetUnsafe() noexcept {
        m_writeIndex.store(0, std::memory_order_relaxed);
        m_readIndex.store(0, std::memory_order_relaxed);
    }

private:
    static constexpr usize kMask = Capacity - 1;

    alignas(64) std::atomic<usize>    m_writeIndex{0};
    alignas(64) std::atomic<usize>    m_readIndex{0};
    alignas(64) std::array<T, Capacity> m_storage{};
};

#if defined(_MSC_VER)
    #pragma warning(pop)
#endif

} // namespace ixion