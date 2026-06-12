#include "sensorcore/Protocol.h"

#include <cerrno>
#include <climits>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace sensorcore
{
namespace
{

// 去掉协议行末尾的 CR/LF，兼容 \n 和 \r\n。
void trim_line_end(std::string* line)
{
    while (!line->empty() && (line->back() == '\n' || line->back() == '\r'))
    {
        line->pop_back();
    }
}

} // namespace

// 解析正整数数量，拒绝空字符串、非数字、0 和过大的值。
bool parse_positive_count(const std::string& text, std::size_t* value)
{
    if (text.empty())
    {
        return false;
    }

    for (char ch : text)
    {
        if (!std::isdigit(static_cast<unsigned char>(ch)))
        {
            return false;
        }
    }

    errno = 0;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' || parsed == 0 || parsed > INT_MAX)
    {
        return false;
    }

    *value = static_cast<std::size_t>(parsed);
    return true;
}

// 解析客户端发来的一行协议命令。
Request parse_request_line(std::string line)
{
    trim_line_end(&line);

    if (line == "GET latest")
    {
        Request request;
        request.ok = true;
        request.command = Command::Latest;
        return request;
    }

    const std::string history_prefix = "GET history ";
    if (line.compare(0, history_prefix.size(), history_prefix) == 0)
    {
        Request request;
        request.command = Command::History;
        const std::string count_text = line.substr(history_prefix.size());
        if (!parse_positive_count(count_text, &request.history_count))
        {
            request.error = "history requires a positive integer";
            return request;
        }
        request.ok = true;
        return request;
    }

    if (line == "SUB")
    {
        Request request;
        request.ok = true;
        request.command = Command::Subscribe;
        return request;
    }

    Request request;
    request.error = "unknown command";
    return request;
}

// 构造 latest 查询命令。
std::string make_latest_request()
{
    return "GET latest\n";
}

// 构造 history 查询命令。
std::string make_history_request(std::size_t count)
{
    return "GET history " + std::to_string(count) + "\n";
}

// 构造订阅命令。
std::string make_subscribe_request()
{
    return "SUB\n";
}

// 将一条 Reading 转换成协议响应中的数据片段。
std::string format_reading(const Reading& reading)
{
    std::ostringstream oss;
    oss << reading.name << ' ' << reading.value << ' ' << reading.unit;
    return oss.str();
}

// 构造 latest 响应；没有数据时返回错误。
std::string make_latest_response(const std::vector<Reading>& history)
{
    if (history.empty())
    {
        return make_error_response("no data");
    }

    return "OK latest " + format_reading(history.back()) + "\n";
}

// 构造 history 响应，最多返回调用方请求的 count 条。
std::string make_history_response(const std::vector<Reading>& history, std::size_t count)
{
    const std::size_t actual = history.size() < count ? history.size() : count;
    std::ostringstream oss;
    oss << "OK history " << actual << '\n';

    const std::size_t start = history.size() - actual;
    for (std::size_t i = start; i < history.size(); ++i)
    {
        oss << format_reading(history[i]) << '\n';
    }
    oss << "END\n";
    return oss.str();
}

// 构造 ERR 响应。
std::string make_error_response(const std::string& message)
{
    return "ERR " + message + "\n";
}

} // namespace sensorcore
