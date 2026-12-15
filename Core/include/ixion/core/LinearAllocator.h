#pragma once

#include "ixion/core/Allocator.h"
#include "ixion/core/MemoryBudget.h"

namespace ixion {

class LinearAllocator final : public IAllocator {
public:
    LinearAllocator(usize capacityBytes,
                    MemoryBudget* budget = nullptr,
                    usize backingAlignment = 64) noexcept;

    LinearAllocator(void* externalBuffer, usize capacityBytes) noexcept;
    ~LinearAllocator() override;

    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;

    bool  IsValid() const noexcept { return m_base != nullptr; }
    void* Allocate(usize size, usize alignment = alignof(std::max_align_t)) noexcept override;
    void  Deallocate(void* ptr) noexcept override;
    void  Reset() noexcept override;

    usize GetUsedBytes() const noexcept override { return m_offset; }
    usize GetCapacityBytes() const noexcept override { return m_capacity; }

private:
    u8*           m_base             = nullptr;
    usize         m_capacity         = 0;
    usize         m_offset           = 0;
    usize         m_backingAlignment = 64;
    MemoryBudget* m_budget           = nullptr;
    bool          m_ownsMemory       = false;
};

} // namespace ixion