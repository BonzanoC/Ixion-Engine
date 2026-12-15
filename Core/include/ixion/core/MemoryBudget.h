#pragma once

#include "ixion/core/Types.h"
#include <atomic>

namespace ixion {

struct MemoryBudgetStats {
    usize currentBytes      = 0;
    usize peakBytes         = 0;
    usize limitBytes        = 0;
    u64   allocationCount   = 0;
    u64   failedAllocations = 0;
    bool  strictMode        = false;
};

class MemoryBudget {
public:
    MemoryBudget() = default;
    explicit MemoryBudget(usize limitBytes, bool strictMode = true) noexcept;

    void Configure(usize limitBytes, bool strictMode) noexcept;
    void ConfigureAsIfTier0(usize budgetBytes = Megabytes(64)) noexcept;

    bool TryReserve(usize bytes) noexcept;
    void Release(usize bytes) noexcept;

    MemoryBudgetStats GetStats() const noexcept;
    void ResetStats() noexcept;

private:
    std::atomic<usize> m_currentBytes{0};
    std::atomic<usize> m_peakBytes{0};
    std::atomic<usize> m_limitBytes{0};
    std::atomic<u64>   m_allocationCount{0};
    std::atomic<u64>   m_failedAllocations{0};
    std::atomic<bool>  m_strictMode{false};
};

} // namespace ixion