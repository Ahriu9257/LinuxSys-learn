#ifndef SENSORCORE_PROTOCOL_H
#define SENSORCORE_PROTOCOL_H

#include "sensorcore/Sensor.h"

#include <cstddef>
#include <string>
#include <vector>

namespace sensorcore
{

// sensorctl 与 sensord 支持的文本协议命令。
enum class Command
{
    Latest,
    History,
    Subscribe
};

// 解析后的客户端请求；ok 为 false 时 error 说明原因。
struct Request
{
    bool ok = false;
    Command command = Command::Latest;
    std::size_t history_count = 0;
    std::string error;
};

// 解析一行客户端请求，例如 GET latest、GET history N 或 SUB。
Request parse_request_line(std::string line);

// 解析正整数数量，供 history 参数和 sensorctl 复用。
bool parse_positive_count(const std::string& text, std::size_t* value);

// 构造 sensorctl 发送给服务端的 latest 请求。
std::string make_latest_request();

// 构造 sensorctl 发送给服务端的 history 请求。
std::string make_history_request(std::size_t count);

// 构造 sensorctl 发送给服务端的订阅请求。
std::string make_subscribe_request();

// 将 Reading 格式化为协议中的 name value unit 片段。
std::string format_reading(const Reading& reading);

// 根据历史数据构造 latest 响应。
std::string make_latest_response(const std::vector<Reading>& history);

// 根据历史数据构造 history 响应。
std::string make_history_response(const std::vector<Reading>& history, std::size_t count);

// 构造统一错误响应。
std::string make_error_response(const std::string& message);

} // namespace sensorcore

#endif // SENSORCORE_PROTOCOL_H
