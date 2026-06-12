#include "sensorcore/Protocol.h"

#include <gtest/gtest.h>

namespace
{

sensorcore::Reading reading(const std::string& name, double value, const std::string& unit)
{
    return sensorcore::make_reading(name, value, unit);
}

} // namespace

TEST(ProtocolTest, ParsesLatestRequest)
{
    const sensorcore::Request request = sensorcore::parse_request_line("GET latest\n");
    ASSERT_TRUE(request.ok);
    EXPECT_EQ(sensorcore::Command::Latest, request.command);
}

TEST(ProtocolTest, ParsesHistoryRequest)
{
    const sensorcore::Request request = sensorcore::parse_request_line("GET history 3\r\n");
    ASSERT_TRUE(request.ok);
    EXPECT_EQ(sensorcore::Command::History, request.command);
    EXPECT_EQ(3U, request.history_count);
}

TEST(ProtocolTest, ParsesSubscribeRequest)
{
    const sensorcore::Request request = sensorcore::parse_request_line("SUB");
    ASSERT_TRUE(request.ok);
    EXPECT_EQ(sensorcore::Command::Subscribe, request.command);
}

TEST(ProtocolTest, RejectsZeroHistoryCount)
{
    const sensorcore::Request request = sensorcore::parse_request_line("GET history 0");
    EXPECT_FALSE(request.ok);
    EXPECT_EQ("history requires a positive integer", request.error);
}

TEST(ProtocolTest, RejectsMalformedHistoryCount)
{
    const sensorcore::Request request = sensorcore::parse_request_line("GET history abc");
    EXPECT_FALSE(request.ok);
    EXPECT_EQ("history requires a positive integer", request.error);
}

TEST(ProtocolTest, RejectsUnknownCommand)
{
    const sensorcore::Request request = sensorcore::parse_request_line("PING");
    EXPECT_FALSE(request.ok);
    EXPECT_EQ("unknown command", request.error);
}

TEST(ProtocolTest, BuildsLatestAndHistoryResponses)
{
    std::vector<sensorcore::Reading> history;
    history.push_back(reading("load1", 0.1, "avg"));
    history.push_back(reading("mem_free", 128.0, "kB"));
    history.push_back(reading("load1", 0.2, "avg"));

    EXPECT_EQ("OK latest load1 0.2 avg\n", sensorcore::make_latest_response(history));
    EXPECT_EQ("OK history 2\nmem_free 128 kB\nload1 0.2 avg\nEND\n",
              sensorcore::make_history_response(history, 2));
}
