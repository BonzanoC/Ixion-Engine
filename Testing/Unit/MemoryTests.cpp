#include "ixion/core/LinearAllocator.h"
#include "ixion/core/Log.h"
#include "ixion/core/MemoryBudget.h"
#include "ixion/core/PoolAllocator.h"
#include "ixion/core/StackAllocator.h"

#include <cstdio>
#include <cstring>

using namespace ixion;

namespace {

int g_failedChecks = 0;

void Check(bool condition, const char* name, int line) noexcept {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s (line %d)\n", name, line);
        ++g_failedChecks;
    }
}

#define IX_TEST_CHECK(cond) Check((cond), #cond, __LINE__)

bool IsAligned(const void* ptr, usize alignment) noexcept {
    return ptr != nullptr && (reinterpret_cast<uptr>(ptr) % alignment) == 0;
}

void TestLinearAllocator() {
    LinearAllocator arena(256);
    IX_TEST_CHECK(arena.IsValid());

    void* p8  = arena.Allocate(13, 8);
    void* p16 = arena.Allocate(24, 16);
    void* p64 = arena.Allocate(64, 64);

    IX_TEST_CHECK(IsAligned(p8, 8));
    IX_TEST_CHECK(IsAligned(p16, 16));
    IX_TEST_CHECK(IsAligned(p64, 64));
    IX_TEST_CHECK(arena.Allocate(512, 8) == nullptr);

    arena.Reset();
    IX_TEST_CHECK(arena.GetUsedBytes() == 0);
    IX_TEST_CHECK(arena.Allocate(256, 64) != nullptr);
}

void TestStackAllocator() {
    StackAllocator stack(256);
    IX_TEST_CHECK(stack.IsValid());

    void* first = stack.Allocate(32, 16);
    IX_TEST_CHECK(IsAligned(first, 16));

    const StackAllocator::Marker m1 = stack.GetMarker();
    void* second = stack.Allocate(64, 32);
    IX_TEST_CHECK(IsAligned(second, 32));
    IX_TEST_CHECK(stack.GetUsedBytes() > m1);

    IX_TEST_CHECK(!stack.FreeToMarker(m1 + 1024));
    IX_TEST_CHECK(stack.FreeToMarker(m1));
    IX_TEST_CHECK(stack.GetUsedBytes() == m1);

    void* reused = stack.Allocate(64, 32);
    IX_TEST_CHECK(reused == second);
}

void TestPoolAllocator() {
    PoolAllocator pool(40, 4, 16);
    IX_TEST_CHECK(pool.IsValid());
    IX_TEST_CHECK(pool.GetBlockStride() == 48);

    void* b0 = pool.Allocate(40, 16);
    void* b1 = pool.Allocate(40, 16);
    void* b2 = pool.Allocate(40, 16);
    void* b3 = pool.Allocate(40, 16);
    void* b4 = pool.Allocate(40, 16);

    IX_TEST_CHECK(IsAligned(b0, 16));
    IX_TEST_CHECK(IsAligned(b1, 16));
    IX_TEST_CHECK(IsAligned(b2, 16));
    IX_TEST_CHECK(IsAligned(b3, 16));
    IX_TEST_CHECK(b4 == nullptr);
    IX_TEST_CHECK(pool.GetUsedBlockCount() == 4);

    // Reject oversized or over-aligned requests cleanly
    pool.Deallocate(b1);
    IX_TEST_CHECK(pool.GetUsedBlockCount() == 3);
    IX_TEST_CHECK(pool.Allocate(64, 16) == nullptr);
    IX_TEST_CHECK(pool.Allocate(16, 32) == nullptr);

    void* recycled = pool.Allocate(40, 16);
    IX_TEST_CHECK(recycled == b1);
    IX_TEST_CHECK(pool.GetUsedBlockCount() == 4);

    pool.Reset();
    IX_TEST_CHECK(pool.GetUsedBlockCount() == 0);
}

void TestTier0MemoryBudget() {
    MemoryBudget budget;
    budget.ConfigureAsIfTier0(Kilobytes(2)); // 2048 bytes strict cap

    {
        LinearAllocator a1(Kilobytes(1), &budget);
        IX_TEST_CHECK(a1.IsValid());

        StackAllocator a2(Kilobytes(1), &budget);
        IX_TEST_CHECK(a2.IsValid());

        // Exceeds 2 KB Tier-0 limit -> must fail deterministically
        PoolAllocator a3(64, 4, 16, &budget);
        IX_TEST_CHECK(!a3.IsValid());
        IX_TEST_CHECK(a3.Allocate(64, 16) == nullptr);

        const MemoryBudgetStats mid = budget.GetStats();
        IX_TEST_CHECK(mid.currentBytes == Kilobytes(2));
        IX_TEST_CHECK(mid.peakBytes == Kilobytes(2));
        IX_TEST_CHECK(mid.failedAllocations == 1);
    }

    // After allocators leave scope, budget must return to 0 while preserving peak
    const MemoryBudgetStats after = budget.GetStats();
    IX_TEST_CHECK(after.currentBytes == 0);
    IX_TEST_CHECK(after.peakBytes == Kilobytes(2));
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion Core Memory & Tier-0 Budget test suite...");

    TestLinearAllocator();
    TestStackAllocator();
    TestPoolAllocator();
    TestTier0MemoryBudget();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL MEMORY TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "MEMORY TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}