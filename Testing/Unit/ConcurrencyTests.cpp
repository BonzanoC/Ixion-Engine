#include "ixion/core/Log.h"
#include "ixion/core/SpscRingBuffer.h"

#include <cstdio>
#include <thread>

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

struct CanTelemetryFrame {
    u32 canId    = 0;
    u32 sequence = 0;
    f32 rpm      = 0.0f;
    f32 pressure = 0.0f;
};

void TestSingleThreadBoundaries() {
    SpscRingBuffer<u32, 4> ring{};
    IX_TEST_CHECK(ring.IsEmptyApprox());
    IX_TEST_CHECK(ring.GetCapacity() == 4);

    IX_TEST_CHECK(ring.TryPush(10));
    IX_TEST_CHECK(ring.TryPush(20));
    IX_TEST_CHECK(ring.TryPush(30));
    IX_TEST_CHECK(ring.TryPush(40));
    IX_TEST_CHECK(!ring.TryPush(50)); // Full

    u32 value = 0;
    IX_TEST_CHECK(ring.TryPop(value) && value == 10);
    IX_TEST_CHECK(ring.TryPop(value) && value == 20);
    IX_TEST_CHECK(ring.TryPush(50));
    IX_TEST_CHECK(ring.TryPush(60));
    IX_TEST_CHECK(!ring.TryPush(70)); // Full again after wrap

    IX_TEST_CHECK(ring.TryPop(value) && value == 30);
    IX_TEST_CHECK(ring.TryPop(value) && value == 40);
    IX_TEST_CHECK(ring.TryPop(value) && value == 50);
    IX_TEST_CHECK(ring.TryPop(value) && value == 60);
    IX_TEST_CHECK(!ring.TryPop(value)); // Empty
}

void TestMultithreadedStress() {
    constexpr u32 kTotalFrames = 250000;
    SpscRingBuffer<CanTelemetryFrame, 1024> queue{};

    bool integrityOk = true;

    std::thread producer([&]() {
        for (u32 i = 0; i < kTotalFrames; ++i) {
            CanTelemetryFrame frame{};
            frame.canId    = 0x18FEF100U;
            frame.sequence = i;
            frame.rpm      = 600.0f + static_cast<f32>(i % 1800);
            frame.pressure = 3.5f + static_cast<f32>(i % 10) * 0.1f;

            while (!queue.TryPush(frame)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&]() {
        CanTelemetryFrame received{};
        for (u32 expected = 0; expected < kTotalFrames; ++expected) {
            while (!queue.TryPop(received)) {
                std::this_thread::yield();
            }
            if (received.canId != 0x18FEF100U ||
                received.sequence != expected ||
                received.rpm != (600.0f + static_cast<f32>(expected % 1800))) {
                integrityOk = false;
                break;
            }
        }
    });

    producer.join();
    consumer.join();

    IX_TEST_CHECK(integrityOk);
    IX_TEST_CHECK(queue.IsEmptyApprox());
}

} // namespace

int main() {
    IX_LOG_INFO("Tests", "Running Ixion SPSC Lock-Free RingBuffer test suite...");

    TestSingleThreadBoundaries();
    TestMultithreadedStress();

    if (g_failedChecks == 0) {
        IX_LOG_INFO("Tests", "ALL CONCURRENCY TESTS PASSED.");
        return 0;
    }

    IX_LOG_ERROR("Tests", "CONCURRENCY TESTS FAILED (%d checks).", g_failedChecks);
    return 1;
}