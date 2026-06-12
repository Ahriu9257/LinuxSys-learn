#include "sensorcore/Fd.h"
#include "sensorcore/Protocol.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <system_error>

namespace
{

const char* kDefaultSocketPath = "/tmp/sensord.sock";

// 打印 sensorctl 的命令行用法。
void print_usage()
{
    std::cerr << "usage: sensorctl [--socket PATH] latest|history N|sub\n";
}

// 完整写出请求，处理短写和 EINTR。
bool write_all(int fd, const std::string& data)
{
    std::size_t written = 0;
    while (written < data.size())
    {
        const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n > 0)
        {
            written += static_cast<std::size_t>(n);
            continue;
        }

        if (n == -1 && errno == EINTR)
        {
            continue;
        }

        return false;
    }
    return true;
}

// 连接到 sensord 的 Unix domain socket。
sensorcore::Fd connect_socket(const std::string& path)
{
    sensorcore::Fd fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (!fd)
    {
        throw std::system_error(errno, std::generic_category(), "socket");
    }

    sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::connect(fd.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == -1)
    {
        throw std::system_error(errno, std::generic_category(), "connect " + path);
    }

    return fd;
}

} // namespace

// 解析命令行、发送一条请求，并把服务端响应写到标准输出。
int main(int argc, char* argv[])
{
    std::string socket_path = kDefaultSocketPath;
    int arg_index = 1;

    if (argc >= 3 && std::string(argv[1]) == "--socket")
    {
        socket_path = argv[2];
        arg_index = 3;
    }

    if (arg_index >= argc)
    {
        print_usage();
        return EXIT_FAILURE;
    }

    std::string request;
    const std::string action = argv[arg_index];
    if (action == "latest" && arg_index + 1 == argc)
    {
        request = sensorcore::make_latest_request();
    }
    else if (action == "history" && arg_index + 2 == argc)
    {
        std::size_t count = 0;
        if (!sensorcore::parse_positive_count(argv[arg_index + 1], &count))
        {
            std::cerr << "history N requires a positive integer\n";
            return EXIT_FAILURE;
        }
        request = sensorcore::make_history_request(count);
    }
    else if (action == "sub" && arg_index + 1 == argc)
    {
        request = sensorcore::make_subscribe_request();
    }
    else
    {
        print_usage();
        return EXIT_FAILURE;
    }

    try
    {
        sensorcore::Fd fd = connect_socket(socket_path);
        if (!write_all(fd.get(), request))
        {
            std::perror("write");
            return EXIT_FAILURE;
        }

        char buffer[512];
        while (true)
        {
            const ssize_t n = ::read(fd.get(), buffer, sizeof(buffer));
            if (n > 0)
            {
                std::cout.write(buffer, n);
                std::cout.flush();
                continue;
            }
            if (n == 0)
            {
                break;
            }
            if (errno == EINTR)
            {
                continue;
            }
            std::perror("read");
            return EXIT_FAILURE;
        }
    }
    catch (const std::exception& ex)
    {
        std::cerr << "sensorctl: " << ex.what() << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
