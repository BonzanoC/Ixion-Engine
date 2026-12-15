#include "ixion/core/MemoryBudget.h"
#include "ixion/core/Log.h"

namespace ixion {

MemoryBudget::MemoryBudget(usize limitBytes, bool strictMode) noexcept {
    Configure(limitBytes, strictMode);
}

void MemoryBudget::Configure(usize limitBytes, bool strictMode) noexcept {
    m_limitBytes.store(limitBytes, std::memory_order_release);
    m_strictMode.store(strictMode, std::memory_order_release);
}

void MemoryBudget::ConfigureAsIfTier0(usize budgetBytes) noexcept {
    Configure(budgetBytes, true);
    IX_LOG_INFO("Memory", "MemoryBudget configured as-if-Tier-0 (strict cap: %zu bytes)", budgetBytes);
}

bool MemoryBudget::TryReserve(usize bytes) noexcept {
    if (bytes == 0) {
        return true;
    }

    const bool strict = m_strictMode.load(std::memory_order_acquire);
    const usize limit = m_limitBytes.load(std::memory_order_acquire);

    usize current = m_currentBytes.load(std::memory_order_relaxed);
    for (;;) {
        if (bytes > (static_cast<usize>(-1) - current)) {
            m_failedAllocations.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        const usize next = current + bytes;
        if (strict && next > limit) {
            m_failedAllocations.fetch_add(1, std::memory_order_relaxed);
            IX_LOG_WARN("Memory", "Budget exceeded: requested %zu bytes (used: %zu / limit: %zu)",
                        bytes, current, limit);
            return false;
        }

        if (m_currentBytes.compare_exchange_weak(
                current, next, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            m_allocationCount.fetch_add(1, std::memory_order_relaxed);

            usize peak = m_peakBytes.load(std::memory_order_relaxed);
            while (next > peak && !m_peakBytes.compare_exchange_weak(
                       peak, next, std::memory_order_relaxed, std::memory_order_relaxed)) {
            }
            return true;
        }
    }
}

void MemoryBudget::Release(usize bytes) noexcept {
    if (bytes == 0) {
        return;
    }

    usize current = m_currentBytes.load(std::memory_order_relaxed);
    for (;;) {
        const usize next = (bytes >= current) ? 0 : (current - bytes);
        if (m_currentBytes.compare_exchange_weak(
                current, next, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return;
        }
    }
}

MemoryBudgetStats MemoryBudget::GetStats() const noexcept {
    MemoryBudgetStats stats{};
    stats.currentBytes      = m_currentBytes.load(std::memory_order_acquire);
    stats.peakBytes         = m_peakBytes.load(std::memory_order_acquire);
    stats.limitBytes        = m_limitBytes.load(std::memory_order_acquire);
    stats.allocationCount   = m_allocationCount.load(std::memory_order_acquire);
    stats.failedAllocations = m_failedAllocations.load(std::memory_order_acquire);
    stats.strictMode        = m_strictMode.load(std::memory_order_acquire);
    return stats;
}

void MemoryBudget::ResetStats() noexcept {
    m_currentBytes.store(0, std::memory_order_release);
    m_peakBytes.store(0, std::memory_order_release);
    m_allocationCount.store(0, std::memory_order_release);
    m_failedAllocations.store(0, std::memory_order_release);
}

} // namespace ixion