#include "MockSensorSource.h"

#include "sensorcore/RingBuffer.h"
#include "sensorcore/Sampler.h"
#include "sensorcore/Sensor.h"

#include <gtest/gtest.h>
#include <memory>
#include <vector>

TEST(SamplerTest, MockSourceFeedsDeterministicReadingsIntoRingBuffer)
{
    std::vector<sensorcore::Reading> readings;
    readings.push_back(sensorcore::make_reading("mock", 1.0, "unit"));
    readings.push_back(sensorcore::make_reading("mock", 2.0, "unit"));
    readings.push_back(sensorcore::make_reading("mock", 3.0, "unit"));

    std::vector<std::unique_ptr<sensorcore::ISensorSource>> sources;
    sources.push_back(std::unique_ptr<sensorcore::ISensorSource>(new MockSensorSource(readings)));

    sensorcore::RingBuffer<sensorcore::Reading> buffer(2);
    sensorcore::Sampler sampler(std::move(sources), buffer, std::chrono::milliseconds(1));

    sampler.sample_once();
    sampler.sample_once();
    sampler.sample_once();

    const std::vector<sensorcore::Reading> snapshot = buffer.snapshot();
    ASSERT_EQ(2U, snapshot.size());
    EXPECT_EQ(2.0, snapshot[0].value);
    EXPECT_EQ(3.0, snapshot[1].value);
}
