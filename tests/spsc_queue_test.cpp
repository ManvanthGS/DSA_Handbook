/**
 * @file spsc_queue_test.cpp
 * @brief Unit tests for the SPSCQueue data structure.
 *
 * This file contains test cases for SPSCQueue covering empty/full state,
 * FIFO ordering, capacity bounds, circular wrap-around, and edge cases.
 */

#include "data_structures/queue/spsc_queue.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <thread>

namespace
{

template <typename T>
bool pushValue(SPSCQueue<T>& queue, T val)
{
    return queue.try_push(val);
}

struct TestPayload
{
    uint64_t seq{0};
    uint64_t tag{0};

    static TestPayload make(uint64_t seq)
    {
        return {seq, seq * 0x9E3779B97F4A7C15ULL};
    }

    [[nodiscard]] bool isValidFor(uint64_t expectedSeq) const
    {
        return seq == expectedSeq && tag == expectedSeq * 0x9E3779B97F4A7C15ULL;
    }
};

void runConcurrentTransferTest(uint32_t capacity,
                               uint64_t itemCount,
                               bool slowConsumer = false,
                               bool slowProducer = false,
                               bool tightSpin = false)
{
    SPSCQueue<TestPayload> queue(capacity);

    uint64_t consumedCount = 0;
    uint64_t expectedSeq = 1;
    uint64_t observedBadSeq = 0;
    uint64_t expectedBadSeq = 0;
    bool integrityFailed = false;
    std::atomic<int> readyCount{0};
    std::atomic<bool> startFlag{false};
    std::atomic<bool> stopRequested{false};

    std::thread producer([&]() {
        readyCount.fetch_add(1);
        while (!startFlag.load())
        {
            std::this_thread::yield();
        }

        if (slowProducer)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        for (uint64_t seq = 1; seq <= itemCount && !stopRequested.load(); ++seq)
        {
            TestPayload payload = TestPayload::make(seq);
            while (!queue.try_push(payload))
            {
                if (stopRequested.load())
                {
                    return;
                }
                if (!tightSpin)
                {
                    std::this_thread::yield();
                }
            }

            if (slowProducer && (seq % 128 == 0))
            {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&]() {
        readyCount.fetch_add(1);
        while (!startFlag.load())
        {
            std::this_thread::yield();
        }

        if (slowConsumer)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        TestPayload item{};
        while (consumedCount < itemCount)
        {
            if (!queue.try_pop(item))
            {
                if (!tightSpin)
                {
                    std::this_thread::yield();
                }
                continue;
            }

            if (!item.isValidFor(expectedSeq))
            {
                integrityFailed = true;
                expectedBadSeq = expectedSeq;
                observedBadSeq = item.seq;
                stopRequested.store(true);
                break;
            }

            ++expectedSeq;
            ++consumedCount;

            if (slowConsumer && (consumedCount % 128 == 0))
            {
                std::this_thread::yield();
            }
        }
    });

    while (readyCount.load() < 2)
    {
        std::this_thread::yield();
    }
    startFlag.store(true);

    producer.join();
    consumer.join();

    EXPECT_FALSE(integrityFailed)
        << "Expected seq " << expectedBadSeq << " but got " << observedBadSeq;
    EXPECT_EQ(consumedCount, itemCount);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

} // namespace

/**
 * @brief Test that a newly constructed queue is empty and not full.
 */
TEST(SPSCQueueTest, InitialStateIsEmptyAndNotFull)
{
    SPSCQueue<int> queue(4);

    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test that popping from an empty queue returns false without modifying output.
 */
TEST(SPSCQueueTest, TryPopOnEmptyReturnsFalseWithoutModifyingOut)
{
    SPSCQueue<int> intQueue(3);
    int intOut = 777;
    EXPECT_FALSE(intQueue.try_pop(intOut));
    EXPECT_EQ(intOut, 777);
    EXPECT_TRUE(intQueue.empty());

    EXPECT_TRUE(pushValue(intQueue, 0));
    EXPECT_FALSE(intQueue.empty());
    EXPECT_TRUE(intQueue.try_pop(intOut));
    EXPECT_EQ(intOut, 0);
    EXPECT_TRUE(intQueue.empty());

    SPSCQueue<std::string> strQueue(3);
    std::string strOut = "unchanged";
    EXPECT_FALSE(strQueue.try_pop(strOut));
    EXPECT_EQ(strOut, "unchanged");
    EXPECT_TRUE(strQueue.empty());
}

/**
 * @brief Test pushing and popping a single element updates state properly.
 */
TEST(SPSCQueueTest, PushAndPopSingleElement)
{
    SPSCQueue<int> queue(4);
    int out = 0;

    EXPECT_TRUE(pushValue(queue, 42));
    EXPECT_FALSE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 42);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test that elements are retrieved in strict FIFO order.
 */
TEST(SPSCQueueTest, FifoOrdering)
{
    SPSCQueue<int> queue(4);
    int out = 0;

    EXPECT_TRUE(pushValue(queue, 10));
    EXPECT_TRUE(pushValue(queue, 20));
    EXPECT_TRUE(pushValue(queue, 30));
    EXPECT_TRUE(pushValue(queue, 40));
    EXPECT_TRUE(queue.full());

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 10);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 20);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 30);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 40);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test that pushing into a full queue returns false without overwriting data.
 */
TEST(SPSCQueueTest, TryPushReturnsFalseWhenFull)
{
    SPSCQueue<int> queue(3);
    int out = 0;

    EXPECT_TRUE(pushValue(queue, 1));
    EXPECT_TRUE(pushValue(queue, 2));
    EXPECT_TRUE(pushValue(queue, 3));
    EXPECT_TRUE(queue.full());

    EXPECT_FALSE(pushValue(queue, 4));
    EXPECT_TRUE(queue.full());

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 1);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 2);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 3);
    EXPECT_TRUE(queue.empty());
}

/**
 * @brief Test circular buffer wrap-around preserves FIFO ordering and capacity.
 */
TEST(SPSCQueueTest, WrapAroundPreservesOrder)
{
    SPSCQueue<int> queue(4);
    int out = 0;

    EXPECT_TRUE(pushValue(queue, 1));
    EXPECT_TRUE(pushValue(queue, 2));
    EXPECT_TRUE(pushValue(queue, 3));

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 1);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 2);
    EXPECT_FALSE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(pushValue(queue, 4));
    EXPECT_TRUE(pushValue(queue, 5));
    EXPECT_TRUE(pushValue(queue, 6));
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(pushValue(queue, 7));

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 3);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 4);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 5);
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 6);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test repeated fill-and-drain cycles across multiple wrap-arounds.
 */
TEST(SPSCQueueTest, RepeatedFillAndDrainCycles)
{
    constexpr uint32_t kCapacity = 3;
    SPSCQueue<int> queue(kCapacity);
    int out = 0;

    for (int cycle = 0; cycle < 5; ++cycle)
    {
        int base = cycle * 10;
        for (uint32_t i = 0; i < kCapacity; ++i)
        {
            EXPECT_TRUE(pushValue(queue, base + static_cast<int>(i)));
        }
        EXPECT_TRUE(queue.full());
        EXPECT_FALSE(pushValue(queue, -1));

        for (uint32_t i = 0; i < kCapacity; ++i)
        {
            ASSERT_TRUE(queue.try_pop(out));
            EXPECT_EQ(out, base + static_cast<int>(i));
        }
        EXPECT_TRUE(queue.empty());
        EXPECT_FALSE(queue.full());
    }
}

/**
 * @brief Test minimum non-zero capacity of 1.
 */
TEST(SPSCQueueTest, CapacityOneEdgeCase)
{
    SPSCQueue<int> queue(1);
    int out = 0;

    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(pushValue(queue, 99));
    EXPECT_FALSE(queue.empty());
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(pushValue(queue, 100));

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 99);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(pushValue(queue, 200));
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, 200);
    EXPECT_TRUE(queue.empty());
}

/**
 * @brief Test zero-capacity queue rejects pushes and pops.
 */
TEST(SPSCQueueTest, ZeroCapacityAlwaysFullAndEmpty)
{
    SPSCQueue<int> queue(0);
    int out = 55;

    EXPECT_TRUE(queue.empty());
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(pushValue(queue, 1));
    EXPECT_FALSE(queue.try_pop(out));
    EXPECT_EQ(out, 55);
}

/**
 * @brief Test queue behavior with non-primitive types such as std::string.
 */
TEST(SPSCQueueTest, SupportsNonPrimitiveTypes)
{
    SPSCQueue<std::string> queue(2);
    std::string out = "initial";

    EXPECT_TRUE(pushValue<std::string>(queue, "alpha"));
    EXPECT_TRUE(pushValue<std::string>(queue, "beta"));
    EXPECT_FALSE(pushValue<std::string>(queue, "gamma"));

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, "alpha");
    EXPECT_TRUE(pushValue<std::string>(queue, "delta"));

    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, "beta");
    ASSERT_TRUE(queue.try_pop(out));
    EXPECT_EQ(out, "delta");
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.try_pop(out));
    EXPECT_EQ(out, "delta");
}

/**
 * @brief Test sliding-window pop/push at full capacity across every buffer index.
 */
TEST(SPSCQueueTest, SlidingWindowFullBoundaryWrapAround)
{
    constexpr uint32_t kCapacity = 4;
    SPSCQueue<int> queue(kCapacity);
    int out = 0;

    for (int i = 0; i < static_cast<int>(kCapacity); ++i)
    {
        EXPECT_TRUE(queue.try_push(i));
    }
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(pushValue(queue, -1));

    // Pop one and push one repeatedly so front and rear wrap around through every slot
    // while staying at the full boundary.
    for (int i = static_cast<int>(kCapacity); i < 20; ++i)
    {
        ASSERT_TRUE(queue.try_pop(out));
        EXPECT_EQ(out, i - static_cast<int>(kCapacity));
        EXPECT_FALSE(queue.full());
        EXPECT_TRUE(queue.try_push(i));
        EXPECT_TRUE(queue.full());
        EXPECT_FALSE(pushValue(queue, -1));
    }

    for (int i = 20 - static_cast<int>(kCapacity); i < 20; ++i)
    {
        ASSERT_TRUE(queue.try_pop(out));
        EXPECT_EQ(out, i);
    }
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test concurrent SPSC transfer preserves strict FIFO order and payload integrity.
 */
TEST(SPSCQueueTest, ConcurrentTransferPreservesOrderAndIntegrity)
{
    runConcurrentTransferTest(64, 100000);
}

/**
 * @brief Test concurrent SPSC transfer with capacity 1 for maximum boundary contention.
 */
TEST(SPSCQueueTest, ConcurrentTransferWithCapacityOne)
{
    runConcurrentTransferTest(1, 20000);
}

/**
 * @brief Test concurrent SPSC transfer when consumer lags and producer hits full().
 */
TEST(SPSCQueueTest, ConcurrentTransferWithSlowConsumer)
{
    runConcurrentTransferTest(8, 10000, /*slowConsumer=*/true, /*slowProducer=*/false);
}

/**
 * @brief Test concurrent SPSC transfer when producer lags and consumer spins on empty().
 */
TEST(SPSCQueueTest, ConcurrentTransferWithSlowProducer)
{
    runConcurrentTransferTest(8, 10000, /*slowConsumer=*/false, /*slowProducer=*/true);
}

/**
 * @brief High-volume tight-spin stress test without yields to maximize race pressure.
 */
TEST(SPSCQueueTest, StressTestHighVolumeTightSpin)
{
    runConcurrentTransferTest(16,
                              1000000,
                              /*slowConsumer=*/false,
                              /*slowProducer=*/false,
                              /*tightSpin=*/true);
}

/**
 * @brief Test concurrent SPSC transfer with heap-allocated std::string payloads.
 */
TEST(SPSCQueueTest, ConcurrentTransferWithNonTrivialString)
{
    constexpr uint32_t kCapacity = 8;
    constexpr uint64_t kItemCount = 20000;
    SPSCQueue<std::string> queue(kCapacity);

    std::atomic<bool> stopRequested{false};
    uint64_t consumedCount = 0;
    bool mismatch = false;
    std::string expectedBad;
    std::string observedBad;

    auto makePayload = [](uint64_t seq) {
        return "spsc-non-sso-heap-payload-sequence-" + std::to_string(seq);
    };

    std::thread producer([&]() {
        for (uint64_t seq = 1; seq <= kItemCount && !stopRequested.load(); ++seq)
        {
            std::string value = makePayload(seq);
            while (!queue.try_push(value))
            {
                if (stopRequested.load())
                {
                    return;
                }
            }
        }
    });

    std::thread consumer([&]() {
        uint64_t expectedSeq = 1;
        std::string item;
        while (consumedCount < kItemCount)
        {
            if (!queue.try_pop(item))
            {
                continue;
            }

            std::string expected = makePayload(expectedSeq);
            if (item != expected)
            {
                mismatch = true;
                expectedBad = expected;
                observedBad = item;
                stopRequested.store(true);
                break;
            }

            ++expectedSeq;
            ++consumedCount;
        }
    });

    producer.join();
    consumer.join();

    EXPECT_FALSE(mismatch) << "Expected '" << expectedBad << "' but got '" << observedBad
                           << "'";
    EXPECT_EQ(consumedCount, kItemCount);
    EXPECT_TRUE(queue.empty());
}

/**
 * @brief Test repeated concurrent empty->full->empty burst waves across threads.
 */
TEST(SPSCQueueTest, ConcurrentBurstAndDrainWaves)
{
    constexpr uint32_t kCapacity = 16;
    constexpr uint64_t kWaves = 200;
    SPSCQueue<uint64_t> queue(kCapacity);

    std::atomic<uint64_t> wavePhase{0};
    std::atomic<bool> stopRequested{false};
    bool mismatch = false;
    uint64_t totalConsumed = 0;

    std::thread producer([&]() {
        uint64_t seq = 1;
        for (uint64_t wave = 1; wave <= kWaves && !stopRequested.load(); ++wave)
        {
            for (uint32_t i = 0; i < kCapacity; ++i)
            {
                while (!queue.try_push(seq))
                {
                    if (stopRequested.load())
                    {
                        return;
                    }
                }
                ++seq;
            }
            wavePhase.store(wave);
            while (wavePhase.load() != 0 && !stopRequested.load())
            {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&]() {
        uint64_t expectedSeq = 1;
        uint64_t val = 0;
        for (uint64_t wave = 1; wave <= kWaves; ++wave)
        {
            while (wavePhase.load() != wave)
            {
                std::this_thread::yield();
            }

            for (uint32_t i = 0; i < kCapacity; ++i)
            {
                while (!queue.try_pop(val))
                {
                }
                if (val != expectedSeq)
                {
                    mismatch = true;
                    stopRequested.store(true);
                    return;
                }
                ++expectedSeq;
                ++totalConsumed;
            }
            wavePhase.store(0);
        }
    });

    producer.join();
    consumer.join();

    EXPECT_FALSE(mismatch);
    EXPECT_EQ(totalConsumed, kWaves * kCapacity);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}
