#ifndef SENSORCORE_SENSOR_H
#define SENSORCORE_SENSOR_H

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace sensorcore
{

// 一条统一的采样结果：时间戳、指标名、数值和单位。
struct Reading
{
    std::chrono::system_clock::time_point timestamp;
    std::string name;
    double value = 0.0;
    std::string unit;
};

// 所有传感器数据源的统一接口，便于真实数据源和测试 mock 复用。
class ISensorSource
{
public:
    virtual ~ISensorSource() = default;

    // 采样一次并返回 Reading，失败时由实现抛异常。
    virtual Reading sample() = 0;
};

// 创建一条带当前时间戳的 Reading。
Reading make_reading(const std::string& name, double value, const std::string& unit);

// 创建读取 /proc/loadavg 的数据源。
std::unique_ptr<ISensorSource> make_loadavg_sensor();

// 创建读取 /proc/meminfo 中 MemFree 的数据源。
std::unique_ptr<ISensorSource> make_memfree_sensor();

// 创建读取 /sys/class/thermal 的 CPU 温度数据源。
std::unique_ptr<ISensorSource> make_cpu_temp_sensor();

// 创建 sensord 默认启用的主机数据源集合。
std::vector<std::unique_ptr<ISensorSource>> make_default_host_sensors();

} // namespace sensorcore

#endif // SENSORCORE_SENSOR_H
