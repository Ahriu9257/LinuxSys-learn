#include "sensorcore/Fd.h"

#include <fcntl.h>
#include <gtest/gtest.h>

TEST(FdTest, MoveTransfersOwnership)
{
    sensorcore::Fd first("/proc/meminfo", O_RDONLY);
    const int original = first.get();

    sensorcore::Fd second(std::move(first));

    EXPECT_FALSE(static_cast<bool>(first));
    EXPECT_TRUE(static_cast<bool>(second));
    EXPECT_EQ(original, second.get());

    std::string content;
    EXPECT_GT(second.read_all(content), 0);
    EXPECT_NE(std::string::npos, content.find("MemFree:"));
}
