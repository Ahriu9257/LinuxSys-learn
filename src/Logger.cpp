#include "sensorcore/Logger.h"

#include <cerrno>
#include <chrono>
#include <ctime>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <utility>
#include <unistd.h>

namespace sensorcore
{
namespace
{

// 生成日志行使用的本地时间戳。
std::string make_timestamp()
{
    const std::time_t now = std::time(nullptr);
    std::tm tm_value;
    if (::localtime_r(&now, &tm_value) == nullptr)
    {
        return "0000-00-00 00:00:00";
    }

    char buffer[32];
    if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm_value) == 0)
    {
        return "0000-00-00 00:00:00";
    }
    return std::string(buffer);
}

// 获取文件大小；日志不存在时按 0 字节处理。
off_t file_size_or_zero(const std::string& path)
{
    struct stat st;
    if (::stat(path.c_str(), &st) == -1)
    {
        if (errno == ENOENT)
        {
            return 0;
        }
        throw std::system_error(errno, std::generic_category(), "stat " + path);
    }
    return st.st_size;
}

} // namespace

// 把日志级别转换成日志文件中的文本。
const char* to_string(Logger::Level level) noexcept
{
    switch (level)
    {
    case Logger::Level::Info:
        return "INFO";
    case Logger::Level::Warning:
        return "WARN";
    case Logger::Level::Error:
        return "ERROR";
    }
    return "UNKNOWN";
}

// 构造日志器并立即打开日志文件。
Logger::Logger(std::string path, std::size_t rotate_bytes)
    : path_(std::move(path)),
      rotate_bytes_(rotate_bytes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    open_locked();
}

// 写一条日志，必要时先执行大小轮转。
void Logger::log(Level level, const std::string& message)
{
    const std::string line = make_timestamp() + " [" + to_string(level) + "] " + message + "\n";

    std::lock_guard<std::mutex> lock(mutex_);
    rotate_if_needed_locked(line.size());
    write_all_locked(line);
}

// 关闭并重新打开当前日志文件。
void Logger::reopen()
{
    std::lock_guard<std::mutex> lock(mutex_);
    fd_.reset();
    open_locked();
}

// 返回当前日志文件路径。
const std::string& Logger::path() const noexcept
{
    return path_;
}

// 返回日志轮转阈值。
std::size_t Logger::rotate_bytes() const noexcept
{
    return rotate_bytes_;
}

// 在锁已持有的前提下打开日志文件。
void Logger::open_locked()
{
    fd_.reset(::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644));
    if (!fd_)
    {
        throw std::system_error(errno, std::generic_category(), "open log " + path_);
    }
}

// 在锁已持有的前提下检查是否需要把当前日志改名为 .1。
void Logger::rotate_if_needed_locked(std::size_t incoming_bytes)
{
    if (rotate_bytes_ == 0)
    {
        return;
    }

    const off_t current_size = file_size_or_zero(path_);
    if (current_size + static_cast<off_t>(incoming_bytes) <= static_cast<off_t>(rotate_bytes_))
    {
        return;
    }

    fd_.reset();
    const std::string rotated = path_ + ".1";
    if (::unlink(rotated.c_str()) == -1 && errno != ENOENT)
    {
        throw std::system_error(errno, std::generic_category(), "unlink " + rotated);
    }

    if (::rename(path_.c_str(), rotated.c_str()) == -1 && errno != ENOENT)
    {
        throw std::system_error(errno, std::generic_category(), "rename " + path_);
    }

    open_locked();
}

// 在锁已持有的前提下完整写入一行日志。
void Logger::write_all_locked(const std::string& line)
{
    std::size_t written = 0;
    while (written < line.size())
    {
        const ssize_t n = ::write(fd_.get(), line.data() + written, line.size() - written);
        if (n > 0)
        {
            written += static_cast<std::size_t>(n);
            continue;
        }

        if (n == -1 && errno == EINTR)
        {
            continue;
        }

        throw std::system_error(errno, std::generic_category(), "write log");
    }
}

} // namespace sensorcore
