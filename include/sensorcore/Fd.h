#ifndef SENSORCORE_FD_H
#define SENSORCORE_FD_H

#include <string>
#include <sys/stat.h>
#include <sys/types.h>

namespace sensorcore
{

// 文件描述符的 RAII 封装：对象有效时持有 fd，析构时自动 close。
class Fd
{
public:
    // 构造一个无效 fd 对象，便于稍后 reset 接管资源。
    Fd() noexcept;

    // 接管一个已经打开的裸 fd。
    explicit Fd(int fd) noexcept;

    // 通过 open 打开路径，失败时抛出带 errno 的 system_error。
    Fd(const std::string& path, int flags, mode_t mode = 0666);

    // 析构时释放当前持有的 fd。
    ~Fd() noexcept;

    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

    // 移动构造：从另一个 Fd 转移 fd 所有权。
    Fd(Fd&& other) noexcept;

    // 移动赋值：先关闭自身 fd，再接管另一个 Fd 的 fd。
    Fd& operator=(Fd&& other) noexcept;

    // 判断当前对象是否持有有效 fd。
    explicit operator bool() const noexcept;

    // 返回裸 fd，只查看不转移所有权。
    int get() const noexcept;

    // 放弃所有权并返回裸 fd，调用者之后负责 close。
    int release() noexcept;

    // 关闭旧 fd，并接管新的 fd。
    void reset(int fd = -1) noexcept;

    // 从当前 fd 循环读取到 EOF，处理短读和 EINTR。
    ssize_t read_all(std::string& out);

private:
    // -1 表示当前对象不持有有效 fd。
    int fd_;
};

} // namespace sensorcore

#endif // SENSORCORE_FD_H
