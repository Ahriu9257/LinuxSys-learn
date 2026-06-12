#ifndef SENSORCORE_TESTS_MOCK_SENSOR_SOURCE_H
#define SENSORCORE_TESTS_MOCK_SENSOR_SOURCE_H

#include "sensorcore/Sensor.h"

#include <stdexcept>
#include <utility>
#include <vector>

class MockSensorSource : public sensorcore::ISensorSource
{
public:
    explicit MockSensorSource(std::vector<sensorcore::Reading> readings)
        : readings_(std::move(readings))
    {
    }

    sensorcore::Reading sample() override
    {
        if (index_ >= readings_.size())
        {
            throw std::runtime_error("MockSensorSource exhausted");
        }
        return readings_[index_++];
    }

private:
    std::vector<sensorcore::Reading> readings_;
    std::size_t index_ = 0;
};

#endif // SENSORCORE_TESTS_MOCK_SENSOR_SOURCE_H
