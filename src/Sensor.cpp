#include "sensorcore/Sensor.h"

#include "sensorcore/Fd.h"

#include <fcntl.h>
#include <unistd.h>

#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace sensorcore
{
namespace
{

// 读取整个文件内容，底层通过 Fd 负责 open/read/close。
std::string read_file(const std::string& path)
{
    Fd fd(path, O_RDONLY);
    std::string content;
    fd.read_all(content);
    return content;
}

// 去掉 sysfs 文本末尾常见的换行符。
std::string trim_line(std::string text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back();
    }
    return text;
}

// 判断 thermal zone 类型名是否像 CPU 温度来源。
bool contains_cpu_hint(const std::string& type)
{
    static const char* hints[] = {"x86_pkg_temp", "TCPU", "cpu", "CPU", "package"};
    for (const char* hint : hints)
    {
        if (type.find(hint) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

// 收集当前主机上可读的 thermal_zone 温度路径。
std::vector<std::string> thermal_zone_paths()
{
    std::vector<std::string> paths;
    for (int i = 0; i < 64; ++i)
    {
        const std::string base = "/sys/class/thermal/thermal_zone" + std::to_string(i);
        if (::access((base + "/temp").c_str(), R_OK) == 0)
        {
            paths.push_back(base);
        }
    }
    return paths;
}

// /proc/loadavg 数据源，只取第一列 1 分钟平均负载。
class ProcLoadAvg : public ISensorSource
{
public:
    // 从 /proc/loadavg 采样 1 分钟平均负载。
    Reading sample() override
    {
        std::istringstream iss(read_file("/proc/loadavg"));
        double load1 = 0.0;
        if (!(iss >> load1))
        {
            throw std::runtime_error("failed to parse /proc/loadavg");
        }
        return make_reading("load_average_1min", load1, "avg");
    }
};

// /proc/meminfo 数据源，扫描 MemFree 行。
class ProcMemFree : public ISensorSource
{
public:
    // 从 /proc/meminfo 采样 MemFree 字段。
    Reading sample() override
    {
        std::istringstream iss(read_file("/proc/meminfo"));
        std::string name;
        double value = 0.0;
        std::string unit;

        while (iss >> name >> value >> unit)
        {
            if (name == "MemFree:")
            {
                return make_reading("mem_free", value, unit);
            }
        }
        throw std::runtime_error("failed to find MemFree in /proc/meminfo");
    }
};

// /sys/class/thermal 数据源，读取 CPU 或备用温度。
class ProcCpuTemp : public ISensorSource
{
public:
    // 优先选择 CPU 相关 thermal zone，找不到时退回第一个可读温度。
    Reading sample() override
    {
        const std::vector<std::string> zones = thermal_zone_paths();
        std::string fallback_temp_path;
        std::string fallback_type;

        for (const std::string& zone : zones)
        {
            std::string type = "unknown";
            try
            {
                type = trim_line(read_file(zone + "/type"));
            }
            catch (const std::exception&)
            {
                // type 文件不可读时，可读的 temp 文件仍可作为备用温度来源。
            }

            const std::string temp_path = zone + "/temp";
            if (fallback_temp_path.empty())
            {
                fallback_temp_path = temp_path;
                fallback_type = type;
            }

            if (contains_cpu_hint(type))
            {
                return read_temperature(temp_path, type);
            }
        }

        if (!fallback_temp_path.empty())
        {
            return read_temperature(fallback_temp_path, fallback_type);
        }

        throw std::runtime_error("no readable thermal_zone*/temp found");
    }

private:
    // 读取毫摄氏度温度并转换成摄氏度 Reading。
    Reading read_temperature(const std::string& temp_path, const std::string& type)
    {
        std::istringstream iss(read_file(temp_path));
        double millidegrees = 0.0;
        if (!(iss >> millidegrees))
        {
            throw std::runtime_error("failed to parse CPU temperature from " + temp_path);
        }
        return make_reading("cpu_temp_" + type, millidegrees / 1000.0, "C");
    }
};

} // namespace

// 组装一条带当前时间戳的通用 Reading。
Reading make_reading(const std::string& name, double value, const std::string& unit)
{
    Reading reading;
    reading.timestamp = std::chrono::system_clock::now();
    reading.name = name;
    reading.value = value;
    reading.unit = unit;
    return reading;
}

// 创建 /proc/loadavg 数据源。
std::unique_ptr<ISensorSource> make_loadavg_sensor()
{
    return std::unique_ptr<ISensorSource>(new ProcLoadAvg());
}

// 创建 /proc/meminfo 的 MemFree 数据源。
std::unique_ptr<ISensorSource> make_memfree_sensor()
{
    return std::unique_ptr<ISensorSource>(new ProcMemFree());
}

// 创建 CPU 温度数据源。
std::unique_ptr<ISensorSource> make_cpu_temp_sensor()
{
    return std::unique_ptr<ISensorSource>(new ProcCpuTemp());
}

// 创建默认主机数据源集合，供 sensord 采样线程使用。
std::vector<std::unique_ptr<ISensorSource>> make_default_host_sensors()
{
    std::vector<std::unique_ptr<ISensorSource>> sensors;
    sensors.push_back(make_loadavg_sensor());
    sensors.push_back(make_memfree_sensor());
    sensors.push_back(make_cpu_temp_sensor());
    return sensors;
}

} // namespace sensorcore
