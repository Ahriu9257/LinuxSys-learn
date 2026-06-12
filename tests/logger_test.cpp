#include "sensorcore/Logger.h"

#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

namespace
{

std::string temp_log_path()
{
    return "/tmp/sensorcore-logger-test-" + std::to_string(static_cast<long long>(::getpid())) + ".log";
}

} // namespace

TEST(LoggerTest, RotatesWhenSizeLimitIsReached)
{
    const std::string path = temp_log_path();
    const std::string rotated = path + ".1";
    ::unlink(path.c_str());
    ::unlink(rotated.c_str());

    sensorcore::Logger logger(path, 96);
    logger.log(sensorcore::Logger::Level::Info, "first message forces bytes into the active log");
    logger.log(sensorcore::Logger::Level::Info, "second message should rotate the active log");

    EXPECT_EQ(0, ::access(path.c_str(), F_OK));
    EXPECT_EQ(0, ::access(rotated.c_str(), F_OK));

    ::unlink(path.c_str());
    ::unlink(rotated.c_str());
}
