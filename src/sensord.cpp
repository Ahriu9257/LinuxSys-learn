#include "sensorcore/Fd.h"
#include "sensorcore/Logger.h"
#include "sensorcore/Protocol.h"
#include "sensorcore/RingBuffer.h"
#include "sensorcore/Sensor.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace
{

// epoll_wait 每次最多取出的事件数量。
const int kMaxEvents = 32;

// 单个客户端请求缓冲上限，防止未换行请求无限增长。
const std::size_t kMaxClientInput = 4096;

// 信号处理函数只能做异步信号安全操作，因此只保存 self-pipe 写端。
volatile sig_atomic_t g_signal_write_fd = -1;

// 写入 self-pipe 的信号类型标记。
enum SignalByte
{
    kSignalStop = 'T',
    kSignalReload = 'H',
    kSignalChild = 'C'
};

// sensord 运行配置，来源可以是默认值、配置文件和命令行覆盖。
struct Config
{
    int interval_ms = 1000;
    std::string socket_path = "/tmp/sensord.sock";
    std::string log_path = "/tmp/sensord.log";
    std::string pid_path = "/tmp/sensord.pid";
    std::string shm_name = "/sensord_ch18_latest";
    std::size_t rotate_bytes = 1024 * 1024;
    std::size_t history_capacity = 128;
};

// 启动选项：包含配置、运行模式和调试/测试控制项。
struct Options
{
    Config config;
    std::string config_path;
    bool foreground = false;
    bool print_stdout = true;
    int max_samples = 0;
};

// 一个已连接客户端的输入缓存和订阅状态。
struct Client
{
    std::string input;
    bool subscribed = false;
};

// 父进程和 worker 进程共享的聚合状态。
struct SharedWorkerState
{
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    unsigned long sequence;
    int stop;
    char name[64];
    char unit[16];
    double latest_value;
    double average_value;
    unsigned long sample_count;
};

// worker 进程及其共享内存资源的所有权记录。
struct Worker
{
    sensorcore::Fd fd;
    SharedWorkerState* shared = nullptr;
    pid_t pid = -1;
    bool sync_initialized = false;
    bool child_reaped = false;
    std::string shm_name;
};

// 信号处理函数：把信号翻译成 1 字节写入 self-pipe。
void signal_handler(int signo)
{
    unsigned char code = kSignalStop;
    if (signo == SIGHUP)
    {
        code = kSignalReload;
    }
    else if (signo == SIGCHLD)
    {
        code = kSignalChild;
    }

    const int fd = g_signal_write_fd;
    if (fd != -1)
    {
        const int saved_errno = errno;
        (void)::write(fd, &code, 1);
        errno = saved_errno;
    }
}

// 去掉配置行两端空白。
std::string trim(const std::string& text)
{
    const std::string whitespace = " \t\r\n";
    const std::size_t begin = text.find_first_not_of(whitespace);
    if (begin == std::string::npos)
    {
        return "";
    }
    const std::size_t end = text.find_last_not_of(whitespace);
    return text.substr(begin, end - begin + 1);
}

// 解析非负 int，并拒绝格式错误或越界值。
bool parse_int(const std::string& text, int* value)
{
    errno = 0;
    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' ||
        parsed < 0 || parsed > INT_MAX)
    {
        return false;
    }
    *value = static_cast<int>(parsed);
    return true;
}

// 解析正整数 int。
bool parse_positive_int(const std::string& text, int* value)
{
    return parse_int(text, value) && *value > 0;
}

// 解析 size_t，用于容量和字节数配置。
bool parse_size(const std::string& text, std::size_t* value)
{
    errno = 0;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0')
    {
        return false;
    }
    *value = static_cast<std::size_t>(parsed);
    return true;
}

// 打印 sensord 的命令行用法。
void print_usage()
{
    std::cerr
        << "usage: sensord [-f] [-c CONF] [-s SOCK] [--samples N]\n"
        << "               [--interval-ms N] [--log PATH] [--rotate-size BYTES]\n"
        << "               [--history-capacity N] [--pid-file PATH] [--shm-name NAME]\n";
}

// 解析命令行参数，并写入 Options。
bool parse_args(int argc, char* argv[], Options* options)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "-f")
        {
            options->foreground = true;
            continue;
        }
        if (arg == "--no-stdout")
        {
            options->print_stdout = false;
            continue;
        }
        if ((arg == "-c" || arg == "--config") && i + 1 < argc)
        {
            options->config_path = argv[++i];
            continue;
        }
        if ((arg == "-s" || arg == "--socket") && i + 1 < argc)
        {
            options->config.socket_path = argv[++i];
            continue;
        }
        if (arg == "--samples" && i + 1 < argc)
        {
            if (!parse_int(argv[++i], &options->max_samples))
            {
                return false;
            }
            continue;
        }
        if (arg == "--interval-ms" && i + 1 < argc)
        {
            if (!parse_positive_int(argv[++i], &options->config.interval_ms))
            {
                return false;
            }
            continue;
        }
        if (arg == "--log" && i + 1 < argc)
        {
            options->config.log_path = argv[++i];
            continue;
        }
        if (arg == "--rotate-size" && i + 1 < argc)
        {
            if (!parse_size(argv[++i], &options->config.rotate_bytes))
            {
                return false;
            }
            continue;
        }
        if (arg == "--history-capacity" && i + 1 < argc)
        {
            if (!parse_size(argv[++i], &options->config.history_capacity) ||
                options->config.history_capacity == 0)
            {
                return false;
            }
            continue;
        }
        if (arg == "--pid-file" && i + 1 < argc)
        {
            options->config.pid_path = argv[++i];
            continue;
        }
        if (arg == "--shm-name" && i + 1 < argc)
        {
            options->config.shm_name = argv[++i];
            continue;
        }
        if (arg == "--help")
        {
            print_usage();
            std::exit(EXIT_SUCCESS);
        }
        return false;
    }
    return true;
}

// 把一个 key=value 配置项应用到 Config。
bool apply_config_entry(const std::string& key, const std::string& value, Config* config)
{
    if (key == "interval_ms")
    {
        return parse_positive_int(value, &config->interval_ms);
    }
    if (key == "socket_path")
    {
        config->socket_path = value;
        return true;
    }
    if (key == "log_path")
    {
        config->log_path = value;
        return true;
    }
    if (key == "pid_path")
    {
        config->pid_path = value;
        return true;
    }
    if (key == "shm_name")
    {
        config->shm_name = value;
        return true;
    }
    if (key == "rotate_bytes")
    {
        return parse_size(value, &config->rotate_bytes);
    }
    if (key == "history_capacity")
    {
        return parse_size(value, &config->history_capacity) && config->history_capacity > 0;
    }
    return true;
}

// 读取配置文件，支持注释和 key=value 格式。
bool load_config_file(const std::string& path, Config* config, std::string* error)
{
    std::ifstream in(path);
    if (!in)
    {
        *error = "open " + path;
        return false;
    }

    std::string line;
    int line_no = 0;
    while (std::getline(in, line))
    {
        ++line_no;
        const std::size_t comment = line.find('#');
        if (comment != std::string::npos)
        {
            line.erase(comment);
        }
        line = trim(line);
        if (line.empty())
        {
            continue;
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            *error = path + ":" + std::to_string(line_no) + ": expected key=value";
            return false;
        }

        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key.empty() || value.empty() || !apply_config_entry(key, value, config))
        {
            *error = path + ":" + std::to_string(line_no) + ": invalid value";
            return false;
        }
    }
    return true;
}

// 加载启动配置：先解析命令行，再读配置文件，最后让命令行覆盖文件值。
void load_startup_config(int argc, char* argv[], Options* options)
{
    if (!parse_args(argc, argv, options))
    {
        print_usage();
        throw std::runtime_error("invalid command line");
    }

    if (!options->config_path.empty())
    {
        Config file_config = options->config;
        std::string error;
        if (!load_config_file(options->config_path, &file_config, &error))
        {
            throw std::runtime_error("failed to read config: " + error);
        }
        options->config = file_config;

        // 命令行参数优先级高于配置文件。
        if (!parse_args(argc, argv, options))
        {
            print_usage();
            throw std::runtime_error("invalid command line");
        }
    }

    if (!options->foreground)
    {
        options->print_stdout = false;
    }
}

// 用当前 errno 抛出 system_error，统一 POSIX 错误处理。
void throw_errno(const std::string& what)
{
    throw std::system_error(errno, std::generic_category(), what);
}

// 把 fd 设置成非阻塞模式。
void set_nonblock(int fd)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1)
    {
        throw_errno("fcntl O_NONBLOCK");
    }
}

// 创建非阻塞 close-on-exec pipe，返回读端并通过参数给出写端。
sensorcore::Fd make_pipe_read_end(int* write_fd)
{
    int fds[2] = {-1, -1};
    if (::pipe2(fds, O_NONBLOCK | O_CLOEXEC) == -1)
    {
        throw_errno("pipe2");
    }
    *write_fd = fds[1];
    return sensorcore::Fd(fds[0]);
}

// 把 fd 加入 epoll 监听读事件。
void add_epoll_fd(int epfd, int fd)
{
    epoll_event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = fd;
    if (::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) == -1)
    {
        throw_errno("epoll_ctl add");
    }
}

// 从 epoll 中移除 fd；关闭 fd 由调用方负责。
void remove_epoll_fd(int epfd, int fd)
{
    (void)::epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
}

// 读空非阻塞 fd 中的待处理字节，用于 pipe 事件合并。
void drain_fd(int fd)
{
    char buffer[128];
    while (true)
    {
        const ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n > 0)
        {
            continue;
        }
        if (n == -1 && errno == EINTR)
        {
            continue;
        }
        if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            return;
        }
        return;
    }
}

// 向 pipe 写入一个字节，供线程或信号路径唤醒 epoll。
void write_pipe_byte(int fd, unsigned char byte)
{
    while (::write(fd, &byte, 1) == -1)
    {
        if (errno == EINTR)
        {
            continue;
        }
        return;
    }
}

// 完整发送 socket 响应，使用 MSG_NOSIGNAL 避免 SIGPIPE。
bool write_all_socket(int fd, const std::string& data)
{
    std::size_t sent = 0;
    while (sent < data.size())
    {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0)
        {
            sent += static_cast<std::size_t>(n);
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

// 安全复制短字符串到共享内存的定长字符数组。
void copy_field(char* dst, std::size_t dst_size, const std::string& value)
{
    if (dst_size == 0)
    {
        return;
    }
    std::strncpy(dst, value.c_str(), dst_size - 1);
    dst[dst_size - 1] = '\0';
}

// 初始化进程间共享的 mutex/cond，供父进程和 worker 同步。
void init_shared_state(SharedWorkerState* shared)
{
    std::memset(shared, 0, sizeof(*shared));

    pthread_mutexattr_t mutex_attr;
    pthread_condattr_t cond_attr;
    if (pthread_mutexattr_init(&mutex_attr) != 0)
    {
        throw std::runtime_error("pthread_mutexattr_init failed");
    }
    if (pthread_condattr_init(&cond_attr) != 0)
    {
        pthread_mutexattr_destroy(&mutex_attr);
        throw std::runtime_error("pthread_condattr_init failed");
    }

    bool mutex_ready = false;
    int rc = pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
    if (rc == 0)
    {
        rc = pthread_condattr_setpshared(&cond_attr, PTHREAD_PROCESS_SHARED);
    }
    if (rc == 0)
    {
        rc = pthread_mutex_init(&shared->mutex, &mutex_attr);
        mutex_ready = rc == 0;
    }
    if (rc == 0)
    {
        rc = pthread_cond_init(&shared->cond, &cond_attr);
    }

    pthread_condattr_destroy(&cond_attr);
    pthread_mutexattr_destroy(&mutex_attr);

    if (rc != 0)
    {
        if (mutex_ready)
        {
            pthread_mutex_destroy(&shared->mutex);
        }
        throw std::runtime_error("failed to initialize process-shared worker sync");
    }
}

// 把 load_average_1min 采样值发布到共享内存并通知 worker。
void publish_to_worker(SharedWorkerState* shared, const sensorcore::Reading& reading)
{
    if (reading.name != "load_average_1min")
    {
        return;
    }

    int rc = pthread_mutex_lock(&shared->mutex);
    if (rc != 0)
    {
        return;
    }
    copy_field(shared->name, sizeof(shared->name), reading.name);
    copy_field(shared->unit, sizeof(shared->unit), reading.unit);
    shared->latest_value = reading.value;
    ++shared->sequence;
    pthread_cond_signal(&shared->cond);
    pthread_mutex_unlock(&shared->mutex);
}

// worker 进程主循环：等待新负载值并维护平均值。
int worker_loop(SharedWorkerState* shared)
{
    unsigned long seen = 0;
    double sum = 0.0;
    unsigned long count = 0;

    while (true)
    {
        int rc = pthread_mutex_lock(&shared->mutex);
        if (rc != 0)
        {
            return EXIT_FAILURE;
        }

        while (seen == shared->sequence && !shared->stop)
        {
            rc = pthread_cond_wait(&shared->cond, &shared->mutex);
            if (rc != 0)
            {
                pthread_mutex_unlock(&shared->mutex);
                return EXIT_FAILURE;
            }
        }

        if (seen == shared->sequence && shared->stop)
        {
            pthread_mutex_unlock(&shared->mutex);
            break;
        }

        seen = shared->sequence;
        sum += shared->latest_value;
        ++count;
        shared->average_value = sum / static_cast<double>(count);
        shared->sample_count = count;
        pthread_mutex_unlock(&shared->mutex);
    }

    return EXIT_SUCCESS;
}

// 子进程入口：打开共享内存、mmap 后进入 worker_loop。
int run_worker_process(const std::string& shm_name)
{
    sensorcore::Fd fd(::shm_open(shm_name.c_str(), O_RDWR, 0));
    if (!fd)
    {
        std::perror("worker shm_open");
        return EXIT_FAILURE;
    }

    void* addr = ::mmap(nullptr, sizeof(SharedWorkerState),
                        PROT_READ | PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (addr == MAP_FAILED)
    {
        std::perror("worker mmap");
        return EXIT_FAILURE;
    }

    SharedWorkerState* shared = static_cast<SharedWorkerState*>(addr);
    const int rc = worker_loop(shared);
    ::munmap(shared, sizeof(SharedWorkerState));
    return rc;
}

// 读取当前可执行文件路径，供 fork 后 execl 自己。
std::string current_executable_path()
{
    char buffer[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (n == -1)
    {
        throw_errno("readlink /proc/self/exe");
    }
    buffer[n] = '\0';
    return std::string(buffer);
}

// 创建共享内存、初始化同步对象，并 fork/exec worker。
Worker start_worker(const std::string& shm_name, const std::string& executable_path)
{
    Worker worker;
    worker.shm_name = shm_name;

    ::shm_unlink(shm_name.c_str());
    worker.fd.reset(::shm_open(shm_name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600));
    if (!worker.fd)
    {
        throw_errno("shm_open " + shm_name);
    }

    if (::ftruncate(worker.fd.get(), sizeof(SharedWorkerState)) == -1)
    {
        throw_errno("ftruncate worker shm");
    }

    void* addr = ::mmap(nullptr, sizeof(SharedWorkerState),
                        PROT_READ | PROT_WRITE, MAP_SHARED, worker.fd.get(), 0);
    if (addr == MAP_FAILED)
    {
        throw_errno("mmap worker shm");
    }

    worker.shared = static_cast<SharedWorkerState*>(addr);
    init_shared_state(worker.shared);
    worker.sync_initialized = true;

    worker.pid = ::fork();
    if (worker.pid == -1)
    {
        throw_errno("fork worker");
    }

    if (worker.pid == 0)
    {
        ::execl(executable_path.c_str(),
                executable_path.c_str(),
                "--worker",
                shm_name.c_str(),
                static_cast<char*>(nullptr));
        _exit(127);
    }

    return worker;
}

// 通知 worker 停止，回收子进程并释放共享内存资源。
void stop_worker(Worker* worker)
{
    if (worker->shared != nullptr && !worker->child_reaped)
    {
        if (pthread_mutex_lock(&worker->shared->mutex) == 0)
        {
            worker->shared->stop = 1;
            pthread_cond_broadcast(&worker->shared->cond);
            pthread_mutex_unlock(&worker->shared->mutex);
        }
    }

    if (worker->pid > 0 && !worker->child_reaped)
    {
        int status = 0;
        while (::waitpid(worker->pid, &status, 0) == -1)
        {
            if (errno == EINTR)
            {
                continue;
            }
            break;
        }
        worker->child_reaped = true;
    }

    if (worker->shared != nullptr)
    {
        if (worker->sync_initialized)
        {
            pthread_cond_destroy(&worker->shared->cond);
            pthread_mutex_destroy(&worker->shared->mutex);
        }
        ::munmap(worker->shared, sizeof(SharedWorkerState));
        worker->shared = nullptr;
    }
    worker->fd.reset();
    if (!worker->shm_name.empty())
    {
        ::shm_unlink(worker->shm_name.c_str());
    }
}

// 非阻塞检查 worker 是否已经退出，响应 SIGCHLD。
void reap_worker_if_ready(Worker* worker)
{
    if (worker->pid <= 0 || worker->child_reaped)
    {
        return;
    }

    int status = 0;
    const pid_t rc = ::waitpid(worker->pid, &status, WNOHANG);
    if (rc == worker->pid)
    {
        worker->child_reaped = true;
    }
}

// 标准双 fork 守护进程化，并把标准输入输出错误重定向到 /dev/null。
void daemonize_process()
{
    pid_t pid = ::fork();
    if (pid == -1)
    {
        throw_errno("fork daemon");
    }
    if (pid > 0)
    {
        std::exit(EXIT_SUCCESS);
    }

    if (::setsid() == -1)
    {
        throw_errno("setsid");
    }

    pid = ::fork();
    if (pid == -1)
    {
        throw_errno("fork daemon second");
    }
    if (pid > 0)
    {
        std::exit(EXIT_SUCCESS);
    }

    ::umask(0);
    if (::chdir("/") == -1)
    {
        throw_errno("chdir /");
    }

    sensorcore::Fd devnull("/dev/null", O_RDWR);
    if (::dup2(devnull.get(), STDIN_FILENO) == -1 ||
        ::dup2(devnull.get(), STDOUT_FILENO) == -1 ||
        ::dup2(devnull.get(), STDERR_FILENO) == -1)
    {
        throw_errno("dup2 /dev/null");
    }
}

// 写入当前进程 PID 文件，便于外部 kill 或检查。
void write_pid_file(const std::string& path)
{
    sensorcore::Fd fd(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const std::string pid = std::to_string(static_cast<long long>(::getpid())) + "\n";
    std::size_t written = 0;
    while (written < pid.size())
    {
        const ssize_t n = ::write(fd.get(), pid.data() + written, pid.size() - written);
        if (n > 0)
        {
            written += static_cast<std::size_t>(n);
            continue;
        }
        if (n == -1 && errno == EINTR)
        {
            continue;
        }
        throw_errno("write pid file");
    }
}

// 安装 SIGINT/SIGTERM/SIGHUP/SIGCHLD 处理函数，并忽略 SIGPIPE。
void install_signal_handlers(int signal_write_fd)
{
    g_signal_write_fd = signal_write_fd;

    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);

    if (::sigaction(SIGINT, &sa, nullptr) == -1 ||
        ::sigaction(SIGTERM, &sa, nullptr) == -1 ||
        ::sigaction(SIGHUP, &sa, nullptr) == -1 ||
        ::sigaction(SIGCHLD, &sa, nullptr) == -1)
    {
        throw_errno("sigaction");
    }

    struct sigaction ignore_pipe;
    std::memset(&ignore_pipe, 0, sizeof(ignore_pipe));
    ignore_pipe.sa_handler = SIG_IGN;
    sigemptyset(&ignore_pipe.sa_mask);
    if (::sigaction(SIGPIPE, &ignore_pipe, nullptr) == -1)
    {
        throw_errno("sigaction SIGPIPE");
    }
}

// 创建、绑定并监听 Unix domain socket 服务端。
sensorcore::Fd make_server_socket(const std::string& path)
{
    if (path.size() >= sizeof(sockaddr_un::sun_path))
    {
        throw std::runtime_error("socket path is too long: " + path);
    }

    sensorcore::Fd fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (!fd)
    {
        throw_errno("socket AF_UNIX");
    }

    ::unlink(path.c_str());

    sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::bind(fd.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == -1 ||
        ::listen(fd.get(), 32) == -1)
    {
        throw_errno("bind/listen " + path);
    }
    set_nonblock(fd.get());
    return fd;
}

// 从 epoll、客户端表和订阅集合中移除客户端并关闭 fd。
void remove_client(int epfd, int fd, std::map<int, Client>* clients, std::set<int>* subscribers)
{
    remove_epoll_fd(epfd, fd);
    clients->erase(fd);
    subscribers->erase(fd);
    ::close(fd);
}

// 接收所有已经排队的新客户端，并加入 epoll。
void accept_clients(int epfd, int server_fd, std::map<int, Client>* clients)
{
    while (true)
    {
        const int fd = ::accept4(server_fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd == -1)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                return;
            }
            throw_errno("accept4");
        }

        add_epoll_fd(epfd, fd);
        (*clients)[fd] = Client();
    }
}

// 处理一行完整客户端命令；返回 true 表示连接继续保留。
bool handle_client_line(int fd,
                        const std::string& line,
                        sensorcore::RingBuffer<sensorcore::Reading>& history,
                        Client* client,
                        std::set<int>* subscribers)
{
    const sensorcore::Request request = sensorcore::parse_request_line(line);
    if (!request.ok)
    {
        (void)write_all_socket(fd, sensorcore::make_error_response(request.error));
        return false;
    }

    if (request.command == sensorcore::Command::Latest)
    {
        const std::vector<sensorcore::Reading> snapshot = history.snapshot();
        (void)write_all_socket(fd, sensorcore::make_latest_response(snapshot));
        return false;
    }

    if (request.command == sensorcore::Command::History)
    {
        const std::vector<sensorcore::Reading> snapshot = history.snapshot();
        (void)write_all_socket(fd, sensorcore::make_history_response(snapshot, request.history_count));
        return false;
    }

    client->subscribed = true;
    subscribers->insert(fd);
    if (!write_all_socket(fd, "OK sub\n"))
    {
        return false;
    }
    return true;
}

// 读取客户端输入，按换行切分协议命令并逐行处理。
void read_client(int epfd,
                 int fd,
                 sensorcore::RingBuffer<sensorcore::Reading>& history,
                 std::map<int, Client>* clients,
                 std::set<int>* subscribers)
{
    std::map<int, Client>::iterator it = clients->find(fd);
    if (it == clients->end())
    {
        remove_client(epfd, fd, clients, subscribers);
        return;
    }

    char buffer[512];
    while (true)
    {
        const ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n > 0)
        {
            it->second.input.append(buffer, static_cast<std::size_t>(n));
            if (it->second.input.size() > kMaxClientInput)
            {
                (void)write_all_socket(fd, sensorcore::make_error_response("request too large"));
                remove_client(epfd, fd, clients, subscribers);
                return;
            }
            continue;
        }
        if (n == 0)
        {
            remove_client(epfd, fd, clients, subscribers);
            return;
        }
        if (errno == EINTR)
        {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            break;
        }
        remove_client(epfd, fd, clients, subscribers);
        return;
    }

    while (true)
    {
        const std::size_t newline = it->second.input.find('\n');
        if (newline == std::string::npos)
        {
            return;
        }

        std::string line = it->second.input.substr(0, newline);
        it->second.input.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }

        if (!handle_client_line(fd, line, history, &it->second, subscribers))
        {
            remove_client(epfd, fd, clients, subscribers);
            return;
        }
    }
}

// 新采样到达时，把最新数据推送给所有订阅客户端。
void push_subscribers(int epfd,
                      sensorcore::RingBuffer<sensorcore::Reading>& history,
                      std::map<int, Client>* clients,
                      std::set<int>* subscribers)
{
    const std::vector<sensorcore::Reading> snapshot = history.snapshot();
    if (snapshot.empty())
    {
        return;
    }

    const std::string line = "DATA latest " + sensorcore::format_reading(snapshot.back()) + "\n";
    std::set<int> failed;
    for (int fd : *subscribers)
    {
        if (clients->find(fd) == clients->end() || !write_all_socket(fd, line))
        {
            failed.insert(fd);
        }
    }

    for (int fd : failed)
    {
        remove_client(epfd, fd, clients, subscribers);
    }
}

// 前台模式下把关键状态打印到 stdout。
void log_stdout(const Options& options, const std::string& message)
{
    if (options.print_stdout)
    {
        std::cout << message << std::endl;
    }
}

} // namespace

// sensord 主入口：启动采样、worker、socket 服务和 epoll 事件循环。
int main(int argc, char* argv[])
{
    if (argc == 3 && std::string(argv[1]) == "--worker")
    {
        return run_worker_process(argv[2]);
    }

    Options options;
    try
    {
        const std::string executable_path = current_executable_path();
        load_startup_config(argc, argv, &options);
        if (!options.foreground)
        {
            daemonize_process();
        }

        std::unique_ptr<sensorcore::Logger> logger(
            new sensorcore::Logger(options.config.log_path, options.config.rotate_bytes));
        write_pid_file(options.config.pid_path);

        int signal_write_fd = -1;
        sensorcore::Fd signal_read_fd = make_pipe_read_end(&signal_write_fd);
        sensorcore::Fd signal_write_owner(signal_write_fd);
        install_signal_handlers(signal_write_fd);

        int sample_write_fd = -1;
        sensorcore::Fd sample_read_fd = make_pipe_read_end(&sample_write_fd);
        sensorcore::Fd sample_write_owner(sample_write_fd);

        Worker worker = start_worker(options.config.shm_name, executable_path);
        sensorcore::Fd server_fd = make_server_socket(options.config.socket_path);
        sensorcore::Fd epoll_fd(::epoll_create1(EPOLL_CLOEXEC));
        if (!epoll_fd)
        {
            throw_errno("epoll_create1");
        }

        add_epoll_fd(epoll_fd.get(), server_fd.get());
        add_epoll_fd(epoll_fd.get(), signal_read_fd.get());
        add_epoll_fd(epoll_fd.get(), sample_read_fd.get());

        sensorcore::RingBuffer<sensorcore::Reading> history(options.config.history_capacity);
        std::atomic<bool> stopping(false);
        std::atomic<bool> sampling_done(false);
        std::atomic<bool> sampling_error(false);
        std::atomic<int> interval_ms(options.config.interval_ms);

        std::thread sampler_thread([&] {
            try
            {
                std::vector<std::unique_ptr<sensorcore::ISensorSource>> sources =
                    sensorcore::make_default_host_sensors();
                int cycles = 0;

                while (!stopping.load())
                {
                    for (const auto& source : sources)
                    {
                        const sensorcore::Reading reading = source->sample();
                        history.push(reading);
                        publish_to_worker(worker.shared, reading);
                    }

                    write_pipe_byte(sample_write_fd, 'S');
                    ++cycles;
                    if (options.max_samples > 0 && cycles >= options.max_samples)
                    {
                        break;
                    }

                    int slept_ms = 0;
                    while (!stopping.load())
                    {
                        const int current_interval = interval_ms.load();
                        if (slept_ms >= current_interval)
                        {
                            break;
                        }
                        const int slice = current_interval - slept_ms < 50 ? current_interval - slept_ms : 50;
                        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
                        slept_ms += slice;
                    }
                }
            }
            catch (const std::exception&)
            {
                sampling_error.store(true);
            }

            sampling_done.store(true);
            write_pipe_byte(sample_write_fd, 'D');
        });

        std::map<int, Client> clients;
        std::set<int> subscribers;
        epoll_event events[kMaxEvents];
        bool running = true;

        logger->log(sensorcore::Logger::Level::Info,
                    "sensord started on " + options.config.socket_path);
        log_stdout(options, "sensord listening on " + options.config.socket_path);

        while (running)
        {
            const int n = ::epoll_wait(epoll_fd.get(), events, kMaxEvents, -1);
            if (n == -1)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                throw_errno("epoll_wait");
            }

            for (int i = 0; i < n; ++i)
            {
                const int fd = events[i].data.fd;
                if (fd == server_fd.get())
                {
                    accept_clients(epoll_fd.get(), server_fd.get(), &clients);
                }
                else if (fd == signal_read_fd.get())
                {
                    unsigned char code = 0;
                    while (true)
                    {
                        const ssize_t r = ::read(signal_read_fd.get(), &code, 1);
                        if (r == 1)
                        {
                            if (code == kSignalReload)
                            {
                                if (!options.config_path.empty())
                                {
                                    Config reloaded = options.config;
                                    std::string error;
                                    if (load_config_file(options.config_path, &reloaded, &error))
                                    {
                                        options.config.interval_ms = reloaded.interval_ms;
                                        options.config.log_path = reloaded.log_path;
                                        options.config.rotate_bytes = reloaded.rotate_bytes;
                                        interval_ms.store(reloaded.interval_ms);
                                        logger.reset(new sensorcore::Logger(reloaded.log_path,
                                                                            reloaded.rotate_bytes));
                                        logger->log(sensorcore::Logger::Level::Info,
                                                    "SIGHUP reloaded config interval_ms=" +
                                                        std::to_string(reloaded.interval_ms));
                                    }
                                    else
                                    {
                                        logger->log(sensorcore::Logger::Level::Warning,
                                                    "SIGHUP reload failed: " + error);
                                    }
                                }
                                else
                                {
                                    logger->reopen();
                                    logger->log(sensorcore::Logger::Level::Info,
                                                "SIGHUP reopened log");
                                }
                            }
                            else if (code == kSignalChild)
                            {
                                reap_worker_if_ready(&worker);
                                if (worker.child_reaped)
                                {
                                    logger->log(sensorcore::Logger::Level::Warning,
                                                "worker process exited");
                                }
                            }
                            else
                            {
                                running = false;
                                stopping.store(true);
                            }
                            continue;
                        }
                        if (r == -1 && errno == EINTR)
                        {
                            continue;
                        }
                        if (r == -1 && (errno == EAGAIN || errno == EWOULDBLOCK))
                        {
                            break;
                        }
                        break;
                    }
                }
                else if (fd == sample_read_fd.get())
                {
                    drain_fd(sample_read_fd.get());
                    push_subscribers(epoll_fd.get(), history, &clients, &subscribers);
                    if (sampling_error.load())
                    {
                        logger->log(sensorcore::Logger::Level::Error, "sampling thread failed");
                        running = false;
                        stopping.store(true);
                    }
                    if (sampling_done.load() && options.max_samples > 0)
                    {
                        running = false;
                        stopping.store(true);
                    }
                }
                else
                {
                    read_client(epoll_fd.get(), fd, history, &clients, &subscribers);
                }
            }
        }

        stopping.store(true);
        if (sampler_thread.joinable())
        {
            sampler_thread.join();
        }

        for (std::map<int, Client>::iterator it = clients.begin(); it != clients.end(); ++it)
        {
            remove_epoll_fd(epoll_fd.get(), it->first);
            ::close(it->first);
        }
        clients.clear();
        subscribers.clear();

        stop_worker(&worker);
        ::unlink(options.config.socket_path.c_str());
        ::unlink(options.config.pid_path.c_str());
        g_signal_write_fd = -1;
        logger->log(sensorcore::Logger::Level::Info, "sensord stopped");
        log_stdout(options, "sensord stopped");
    }
    catch (const std::exception& ex)
    {
        std::cerr << "sensord: " << ex.what() << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
