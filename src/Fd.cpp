#include "sensorcore/Fd.h"

#include <cerrno>
#include <cstddef>
#include <fcntl.h>
#include <system_error>
#include <unistd.h>

namespace sensorcore
{

// 创建一个空的 Fd，占位但不持有任何系统资源。
Fd::Fd() noexcept
    : fd_(-1)
{
}

// 接管调用者传入的裸 fd。
Fd::Fd(int fd) noexcept
    : fd_(fd)
{
}

// 调用 open 打开文件，失败时把 errno 包装成异常。
Fd::Fd(const std::string& path, int flags, mode_t mode)
    : fd_(::open(path.c_str(), flags, mode))
{
    if (fd_ == -1)
    {
        throw std::system_error(errno, std::generic_category(), "open " + path);
    }
}

// 析构时关闭当前 fd，保证资源不会泄漏。
Fd::~Fd() noexcept
{
    reset();
}

// 移动构造：从 other 取走 fd，并让 other 失效。
Fd::Fd(Fd&& other) noexcept
    : fd_(other.release())
{
}

// 移动赋值：先释放自身旧 fd，再接管 other 的 fd。
Fd& Fd::operator=(Fd&& other) noexcept
{
    if (this != &other)
    {
        reset(other.release());
    }
    return *this;
}

// 判断当前对象是否持有有效 fd。
Fd::operator bool() const noexcept
{
    return fd_ != -1;
}

// 返回当前裸 fd，所有权仍归 Fd 对象。
int Fd::get() const noexcept
{
    return fd_;
}

// 释放所有权并返回裸 fd，调用者之后必须自己 close。
int Fd::release() noexcept
{
    const int old = fd_;
    fd_ = -1;
    return old;
}

// 替换当前 fd；如果原来有效，先 close 原 fd。
void Fd::reset(int fd) noexcept
{
    if (fd_ != -1)
    {
        ::close(fd_);
    }
    fd_ = fd;
}

// 循环读取直到 EOF，处理短读和被信号打断的 read。
ssize_t Fd::read_all(std::string& out)
{
    if (!*this)
    {
        throw std::system_error(EBADF, std::generic_category(), "read_all on invalid fd");
    }

    out.clear();
    char buffer[4096];
    ssize_t total = 0;

    while (true)
    {
        const ssize_t n = ::read(fd_, buffer, sizeof(buffer));
        if (n > 0)
        {
            out.append(buffer, static_cast<std::size_t>(n));
            total += n;
            continue;
        }

        if (n == 0)
        {
            return total;
        }

        if (errno == EINTR)
        {
            continue;
        }

        throw std::system_error(errno, std::generic_category(), "read");
    }
}

} // namespace sensorcore
