#pragma once

#include "ixion/core/Allocator.h"
#include "ixion/core/MemoryBudget.h"

namespace ixion {

class PoolAllocator final : public IAllocator {
public:
    PoolAllocator(usize blockSize,
                  usize blockCount,
                  usize alignment = alignof(std::max_align_t),
                  MemoryBudget* budget = nullptr) noexcept;

    ~PoolAllocator() override;

    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;

    bool  IsValid() const noexcept { return m_base != nullptr; }
    void* Allocate(usize size, usize alignment = alignof(std::max_align_t)) noexcept override;
    void  Deallocate(void* ptr) noexcept override;
    void  Reset() noexcept override;

    usize GetUsedBytes() const noexcept override { return m_usedBlocks * m_blockStride; }
    usize GetCapacityBytes() const noexcept override { return m_capacity; }
    usize GetBlockStride() const noexcept { return m_blockStride; }
    usize GetBlockCount() const noexcept { return m_blockCount; }
    usize GetUsedBlockCount() const noexcept { return m_usedBlocks; }

private:
    struct FreeNode {
        FreeNode* next;
    };

    u8*           m_base        = nullptr;
    FreeNode*     m_freeList    = nullptr;
    usize         m_blockStride = 0;
    usize         m_blockCount  = 0;
    usize         m_usedBlocks  = 0;
    usize         m_alignment   = alignof(void*);
    usize         m_capacity    = 0;
    MemoryBudget* m_budget      = nullptr;
};

} // namespace ixion