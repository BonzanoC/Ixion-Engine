#include "ixion/core/StackAllocator.h"

namespace ixion {

StackAllocator::StackAllocator(usize capacityBytes,
                               MemoryBudget* budget,
                               usize backingAlignment) noexcept
    : m_backingAlignment(backingAlignment)
    , m_budget(budget)
{
    if (capacityBytes == 0 || !IsPowerOfTwo(backingAlignment)) {
        return;
    }

    if (m_budget != nullptr && !m_budget->TryReserve(capacityBytes)) {
        return;
    }

    void* mem = AllocateAlignedBacking(capacityBytes, backingAlignment);
    if (mem == nullptr) {
        if (m_budget != nullptr) {
            m_budget->Release(capacityBytes);
        }
        return;
    }

    m_base       = static_cast<u8*>(mem);
    m_capacity   = capacityBytes;
    m_ownsMemory = true;
}

StackAllocator::StackAllocator(void* externalBuffer, usize capacityBytes) noexcept
    : m_base(static_cast<u8*>(externalBuffer))
    , m_capacity(externalBuffer != nullptr ? capacityBytes : 0)
    , m_ownsMemory(false)
{
}

StackAllocator::~StackAllocator() {
    if (m_ownsMemory && m_base != nullptr) {
        FreeAlignedBacking(m_base, m_backingAlignment);
        if (m_budget != nullptr) {
            m_budget->Release(m_capacity);
        }
    }
}

void* StackAllocator::Allocate(usize size, usize alignment) noexcept {
    if (m_base == nullptr || size == 0 || !IsPowerOfTwo(alignment)) {
        return nullptr;
    }

    u8* const currentPtr  = m_base + m_offset;
    const usize adjustment = AlignForwardAdjustment(currentPtr, alignment);
    const usize remaining  = m_capacity - m_offset;

    if (adjustment > remaining || size > (remaining - adjustment)) {
        return nullptr;
    }

    void* alignedPtr = currentPtr + adjustment;
    m_offset += adjustment + size;
    return alignedPtr;
}

void StackAllocator::Deallocate(void*) noexcept {
    // Marker-based stack: use GetMarker() / FreeToMarker() for O(1) rollback with zero header overhead.
}

bool StackAllocator::FreeToMarker(Marker marker) noexcept {
    if (marker > m_offset) {
        return false;
    }
    m_offset = marker;
    return true;
}

void StackAllocator::Reset() noexcept {
    m_offset = 0;
}

} // namespace ixion