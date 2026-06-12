#include "sensorcore/RingBuffer.h"

#include <gtest/gtest.h>
#include <stdexcept>
#include <vector>

TEST(RingBufferTest, RejectsZeroCapacity)
{
    EXPECT_THROW(sensorcore::RingBuffer<int> buffer(0), std::invalid_argument);
}

TEST(RingBufferTest, PreservesInsertionOrderBeforeFull)
{
    sensorcore::RingBuffer<int> buffer(3);
    buffer.push(1);
    buffer.push(2);

    const std::vector<int> snapshot = buffer.snapshot();
    ASSERT_EQ(2U, snapshot.size());
    EXPECT_EQ(1, snapshot[0]);
    EXPECT_EQ(2, snapshot[1]);
}

TEST(RingBufferTest, OverwritesOldestWhenFull)
{
    sensorcore::RingBuffer<int> buffer(3);
    buffer.push(1);
    buffer.push(2);
    buffer.push(3);
    buffer.push(4);

    const std::vector<int> snapshot = buffer.snapshot();
    ASSERT_EQ(3U, snapshot.size());
    EXPECT_EQ(2, snapshot[0]);
    EXPECT_EQ(3, snapshot[1]);
    EXPECT_EQ(4, snapshot[2]);
}

TEST(RingBufferTest, LatestReturnsRequestedTail)
{
    sensorcore::RingBuffer<int> buffer(5);
    for (int i = 1; i <= 5; ++i)
    {
        buffer.push(i);
    }

    const std::vector<int> latest = buffer.latest(2);
    ASSERT_EQ(2U, latest.size());
    EXPECT_EQ(4, latest[0]);
    EXPECT_EQ(5, latest[1]);
}
