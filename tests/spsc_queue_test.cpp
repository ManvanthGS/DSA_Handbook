/**
 * @file spsc_queue_test.cpp
 * @brief Unit tests for the SPSCQueue data structure.
 *
 * This file contains test cases for SPSCQueue covering empty/full state,
 * FIFO ordering, capacity bounds, circular wrap-around, and edge cases.
 */

#include "data_structures/queue/spsc_queue.hpp"
#include <gtest/gtest.h>
#include <string>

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
 * @brief Test that popping from an empty queue returns a default-initialized value.
 */
TEST(SPSCQueueTest, TryPopOnEmptyReturnsDefaultValue)
{
    SPSCQueue<int> intQueue(3);
    EXPECT_EQ(intQueue.try_pop(), 0);
    EXPECT_TRUE(intQueue.empty());

    EXPECT_TRUE(intQueue.try_push(0));
    EXPECT_FALSE(intQueue.empty());
    EXPECT_EQ(intQueue.try_pop(), 0);
    EXPECT_TRUE(intQueue.empty());

    SPSCQueue<std::string> strQueue(3);
    EXPECT_EQ(strQueue.try_pop(), "");
    EXPECT_TRUE(strQueue.empty());
}

/**
 * @brief Test pushing and popping a single element updates state properly.
 */
TEST(SPSCQueueTest, PushAndPopSingleElement)
{
    SPSCQueue<int> queue(4);

    EXPECT_TRUE(queue.try_push(42));
    EXPECT_FALSE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_EQ(queue.try_pop(), 42);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test that elements are retrieved in strict FIFO order.
 */
TEST(SPSCQueueTest, FifoOrdering)
{
    SPSCQueue<int> queue(4);

    EXPECT_TRUE(queue.try_push(10));
    EXPECT_TRUE(queue.try_push(20));
    EXPECT_TRUE(queue.try_push(30));
    EXPECT_TRUE(queue.try_push(40));
    EXPECT_TRUE(queue.full());

    EXPECT_EQ(queue.try_pop(), 10);
    EXPECT_EQ(queue.try_pop(), 20);
    EXPECT_EQ(queue.try_pop(), 30);
    EXPECT_EQ(queue.try_pop(), 40);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}

/**
 * @brief Test that pushing into a full queue returns false without overwriting data.
 */
TEST(SPSCQueueTest, TryPushReturnsFalseWhenFull)
{
    SPSCQueue<int> queue(3);

    EXPECT_TRUE(queue.try_push(1));
    EXPECT_TRUE(queue.try_push(2));
    EXPECT_TRUE(queue.try_push(3));
    EXPECT_TRUE(queue.full());

    EXPECT_FALSE(queue.try_push(4));
    EXPECT_TRUE(queue.full());

    EXPECT_EQ(queue.try_pop(), 1);
    EXPECT_EQ(queue.try_pop(), 2);
    EXPECT_EQ(queue.try_pop(), 3);
    EXPECT_TRUE(queue.empty());
}

/**
 * @brief Test circular buffer wrap-around preserves FIFO ordering and capacity.
 */
TEST(SPSCQueueTest, WrapAroundPreservesOrder)
{
    SPSCQueue<int> queue(4);

    EXPECT_TRUE(queue.try_push(1));
    EXPECT_TRUE(queue.try_push(2));
    EXPECT_TRUE(queue.try_push(3));

    EXPECT_EQ(queue.try_pop(), 1);
    EXPECT_EQ(queue.try_pop(), 2);
    EXPECT_FALSE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(queue.try_push(4));
    EXPECT_TRUE(queue.try_push(5));
    EXPECT_TRUE(queue.try_push(6));
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(queue.try_push(7));

    EXPECT_EQ(queue.try_pop(), 3);
    EXPECT_EQ(queue.try_pop(), 4);
    EXPECT_EQ(queue.try_pop(), 5);
    EXPECT_EQ(queue.try_pop(), 6);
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

    for (int cycle = 0; cycle < 5; ++cycle)
    {
        int base = cycle * 10;
        for (uint32_t i = 0; i < kCapacity; ++i)
        {
            EXPECT_TRUE(queue.try_push(base + static_cast<int>(i)));
        }
        EXPECT_TRUE(queue.full());
        EXPECT_FALSE(queue.try_push(-1));

        for (uint32_t i = 0; i < kCapacity; ++i)
        {
            EXPECT_EQ(queue.try_pop(), base + static_cast<int>(i));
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

    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(queue.try_push(99));
    EXPECT_FALSE(queue.empty());
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(queue.try_push(100));

    EXPECT_EQ(queue.try_pop(), 99);
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());

    EXPECT_TRUE(queue.try_push(200));
    EXPECT_EQ(queue.try_pop(), 200);
    EXPECT_TRUE(queue.empty());
}

/**
 * @brief Test zero-capacity queue rejects pushes and pops default value.
 */
TEST(SPSCQueueTest, ZeroCapacityAlwaysFullAndEmpty)
{
    SPSCQueue<int> queue(0);

    EXPECT_TRUE(queue.empty());
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(queue.try_push(1));
    EXPECT_EQ(queue.try_pop(), 0);
}

/**
 * @brief Test queue behavior with non-primitive types such as std::string.
 */
TEST(SPSCQueueTest, SupportsNonPrimitiveTypes)
{
    SPSCQueue<std::string> queue(2);

    EXPECT_TRUE(queue.try_push("alpha"));
    EXPECT_TRUE(queue.try_push("beta"));
    EXPECT_FALSE(queue.try_push("gamma"));

    EXPECT_EQ(queue.try_pop(), "alpha");
    EXPECT_TRUE(queue.try_push("delta"));

    EXPECT_EQ(queue.try_pop(), "beta");
    EXPECT_EQ(queue.try_pop(), "delta");
    EXPECT_TRUE(queue.empty());
    EXPECT_EQ(queue.try_pop(), "");
}

/**
 * @brief Test sliding-window pop/push at full capacity across every buffer index.
 */
TEST(SPSCQueueTest, SlidingWindowFullBoundaryWrapAround)
{
    constexpr uint32_t kCapacity = 4;
    SPSCQueue<int> queue(kCapacity);

    for (int i = 0; i < static_cast<int>(kCapacity); ++i)
    {
        EXPECT_TRUE(queue.try_push(i));
    }
    EXPECT_TRUE(queue.full());
    EXPECT_FALSE(queue.try_push(-1));

    // Pop one and push one repeatedly so front and rear wrap around through every slot
    // while staying at the full boundary.
    for (int i = static_cast<int>(kCapacity); i < 20; ++i)
    {
        EXPECT_EQ(queue.try_pop(), i - static_cast<int>(kCapacity));
        EXPECT_FALSE(queue.full());
        EXPECT_TRUE(queue.try_push(i));
        EXPECT_TRUE(queue.full());
        EXPECT_FALSE(queue.try_push(-1));
    }

    for (int i = 20 - static_cast<int>(kCapacity); i < 20; ++i)
    {
        EXPECT_EQ(queue.try_pop(), i);
    }
    EXPECT_TRUE(queue.empty());
    EXPECT_FALSE(queue.full());
}
