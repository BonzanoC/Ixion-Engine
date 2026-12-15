#pragma once

#include "ixion/core/Allocator.h"
#include "ixion/core/MemoryBudget.h"

namespace ixion {

class StackAllocator final : public IAllocator {
public:
    using Marker = usize;

    StackAllocator(usize capacityBytes,
                   MemoryBudget* budget = nullptr,
                   usize backingAlignment = 64) noexcept;

    StackAllocator(void* externalBuffer, usize capacityBytes) noexcept;
    ~StackAllocator() override;

    StackAllocator(const StackAllocator&) = delete;
    StackAllocator& operator=(const StackAllocator&) = delete;

    bool   IsValid() const noexcept { return m_base != nullptr; }
    void*  Allocate(usize size, usize alignment = alignof(std::max_align_t)) noexcept override;
    void   Deallocate(void* ptr) noexcept override;
    void   Reset() noexcept override;

    Marker GetMarker() const noexcept { return m_offset; }
    bool   FreeToMarker(Marker marker) noexcept;

    usize  GetUsedBytes() const noexcept override { return m_offset; }
    usize  GetCapacityBytes() const noexcept override { return m_capacity; }

private:
    u8*           m_base             = nullptr;
    usize         m_capacity         = 0;
    usize         m_offset           = 0;
    usize         m_backingAlignment = 64;
    MemoryBudget* m_budget           = nullptr;
    bool          m_ownsMemory       = false;
};

} // namespace ixion