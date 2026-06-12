#ifndef SENSORCORE_LOGGER_H
#define SENSORCORE_LOGGER_H

#include "sensorcore/Fd.h"

#include <cstddef>
#include <mutex>
#include <string>

namespace sensorcore
{

// 简单线程安全日志器：写普通文件，并按大小轮转到 .1。
class Logger
{
public:
    // 日志级别会写入每行日志的方括号中。
    enum class Level
    {
        Info,
        Warning,
        Error
    };

    // 打开日志文件，rotate_bytes 为 0 时表示不按大小轮转。
    Logger(std::string path, std::size_t rotate_bytes);

    // 写一行日志，内部加锁并在需要时先轮转。
    void log(Level level, const std::string& message);

    // 重新打开当前日志文件，供 SIGHUP 或外部 logrotate 后使用。
    void reopen();

    // 返回当前日志路径。
    const std::string& path() const noexcept;

    // 返回轮转阈值字节数。
    std::size_t rotate_bytes() const noexcept;

private:
    // mutex_ 已持有时打开日志 fd。
    void open_locked();

    // mutex_ 已持有时检查并执行日志轮转。
    void rotate_if_needed_locked(std::size_t incoming_bytes);

    // mutex_ 已持有时完整写入一行，处理短写和 EINTR。
    void write_all_locked(const std::string& line);

    // 保护 fd_ 和轮转流程，避免多线程日志写入交错。
    std::mutex mutex_;
    std::string path_;
    std::size_t rotate_bytes_;
    Fd fd_;
};

// 将日志级别转换成写入文件的短字符串。
const char* to_string(Logger::Level level) noexcept;

} // namespace sensorcore

#endif // SENSORCORE_LOGGER_H
