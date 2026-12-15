#include "ixion/core/PoolAllocator.h"

namespace ixion {

PoolAllocator::PoolAllocator(usize blockSize,
                             usize blockCount,
                             usize alignment,
                             MemoryBudget* budget) noexcept
    : m_budget(budget)
{
    if (blockCount == 0 || !IsPowerOfTwo(alignment)) {
        return;
    }

    m_alignment = (alignment < alignof(void*)) ? alignof(void*) : alignment;
    const usize minSize = (blockSize < sizeof(FreeNode)) ? sizeof(FreeNode) : blockSize;
    m_blockStride = static_cast<usize>(AlignForwardAddress(minSize, m_alignment));

    if (m_blockStride == 0 || blockCount > (static_cast<usize>(-1) / m_blockStride)) {
        return;
    }

    const usize totalBytes = m_blockStride * blockCount;
    if (m_budget != nullptr && !m_budget->TryReserve(totalBytes)) {
        return;
    }

    void* mem = AllocateAlignedBacking(totalBytes, m_alignment);
    if (mem == nullptr) {
        if (m_budget != nullptr) {
            m_budget->Release(totalBytes);
        }
        return;
    }

    m_base       = static_cast<u8*>(mem);
    m_blockCount = blockCount;
    m_capacity   = totalBytes;
    Reset();
}

PoolAllocator::~PoolAllocator() {
    if (m_base != nullptr) {
        FreeAlignedBacking(m_base, m_alignment);
        if (m_budget != nullptr) {
            m_budget->Release(m_capacity);
        }
    }
}

void* PoolAllocator::Allocate(usize size, usize alignment) noexcept {
    if (m_freeList == nullptr || size == 0 || size > m_blockStride ||
        !IsPowerOfTwo(alignment) || alignment > m_alignment) {
        return nullptr;
    }

    FreeNode* node = m_freeList;
    m_freeList = node->next;
    ++m_usedBlocks;
    return node;
}

void PoolAllocator::Deallocate(void* ptr) noexcept {
    if (ptr == nullptr || m_base == nullptr || m_usedBlocks == 0) {
        return;
    }

    const uptr address = reinterpret_cast<uptr>(ptr);
    const uptr start   = reinterpret_cast<uptr>(m_base);
    const uptr end     = start + m_capacity;

    if (address < start || address >= end || ((address - start) % m_blockStride) != 0) {
        return;
    }

    auto* node = static_cast<FreeNode*>(ptr);
    node->next = m_freeList;
    m_freeList = node;
    --m_usedBlocks;
}

void PoolAllocator::Reset() noexcept {
    m_freeList   = nullptr;
    m_usedBlocks = 0;

    if (m_base == nullptr || m_blockCount == 0) {
        return;
    }

    for (usize i = m_blockCount; i > 0; --i) {
        auto* node = reinterpret_cast<FreeNode*>(m_base + (i - 1) * m_blockStride);
        node->next = m_freeList;
        m_freeList = node;
    }
}

} // namespace ixion