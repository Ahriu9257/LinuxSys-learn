# LinuxSys-learn sensord

`sensord` 是一个使用 C++14 编写的主机端 Linux 系统编程学习项目。它从 `/proc` 采样真实的 Ubuntu 主机数据，把采样结果存入线程安全的环形缓冲，通过 Unix domain socket 为 `sensorctl` 提供查询服务，支持订阅，支持收到 `SIGHUP` 后重载部分配置，收到 `SIGINT`/`SIGTERM` 后干净退出，并写入可轮转的日志。

## 架构

```text
sensorctl
   |
   | Unix domain socket: GET latest / GET history N / SUB
   v
sensord epoll 事件循环
   |-- 监听 socket
   |-- 客户端 socket
   |-- 用于 SIGINT/SIGTERM/SIGHUP/SIGCHLD 的 self-pipe
   |-- 用于新采样数据通知的 sampling pipe
   |
   +--> RingBuffer<Reading>
   |
   +--> 采样线程
   |       读取 /proc/loadavg 和 /proc/meminfo
   |
   +--> fork 出来的 worker 进程
           读取 POSIX 共享内存，并维护负载平均值聚合结果
```

这份代码只面向 Ubuntu 主机运行。它不假设 IMX6ULL 开发板、交叉编译、内核模块、设备树、Bootloader 或 rootfs 工作流。

## 构建

```sh
cmake -B build
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

生产代码目标使用 C++14。测试目标使用 GoogleTest；部分较新的 GoogleTest 发行版本要求测试二进制使用 C++17 编译，因此 `sensorcore_tests` 单独按 C++17 构建，项目源码本身仍保持 C++14。

## 运行

前台模式：

```sh
build/sensord -f -c sensord.conf
```

守护进程模式：

```sh
build/sensord -c sensord.conf
cat /tmp/sensord.pid
```

覆盖 socket 路径：

```sh
build/sensord -f -c sensord.conf -s /tmp/sensord-dev.sock
```

用于 smoke 或 valgrind 检查的有限次数运行：

```sh
build/sensord -f --samples 2 --interval-ms 10 --socket /tmp/sensord-smoke.sock
```

## sensorctl

```sh
build/sensorctl latest
build/sensorctl history 10
build/sensorctl sub
```

使用自定义 socket：

```sh
build/sensorctl --socket /tmp/sensord-dev.sock latest
build/sensorctl --socket /tmp/sensord-dev.sock history 4
build/sensorctl --socket /tmp/sensord-dev.sock sub
```

协议：

```text
GET latest
GET history N
SUB
```

响应：

```text
OK latest <name> <value> <unit>
OK history <count>
...
END
OK sub
DATA latest <name> <value> <unit>
ERR <message>
```

## 信号

- `SIGINT` / `SIGTERM`：停止采样线程，关闭客户端，停止 worker，删除 socket 文件，删除 PID 文件，然后退出。
- `SIGHUP`：使用 `-c` 时，从配置文件重载 `interval_ms`、`log_path` 和 `rotate_bytes`。未使用 `-c` 时，重新打开当前日志。
- `SIGCHLD`：唤醒 epoll 事件循环，让父进程能在 worker 异常退出时回收它。

会影响已创建资源的设置需要重启后才会生效，例如 `socket_path`、`pid_path`、`history_capacity` 和 `shm_name`。

## 质量检查

普通测试：

```sh
ctest --test-dir build --output-on-failure
```

Valgrind：

```sh
valgrind \
  --leak-check=full \
  --show-leak-kinds=all \
  --error-exitcode=99 \
  build/sensord \
  -f \
  --samples 2 \
  --interval-ms 10 \
  --socket /tmp/sensord-valgrind.sock \
  --log /tmp/sensord-valgrind.log \
  --pid-file /tmp/sensord-valgrind.pid \
  --shm-name /sensord_ch18_valgrind \
  --no-stdout
```

AddressSanitizer：

```sh
cmake -B build-asan -DSENSORCORE_ENABLE_ASAN=ON
cmake --build build-asan -j2
ctest --test-dir build-asan --output-on-failure
ASAN_OPTIONS=detect_leaks=0 build-asan/sensord -f --samples 2 --interval-ms 10 --socket /tmp/sensord-asan.sock --log /tmp/sensord-asan.log --pid-file /tmp/sensord-asan.pid --shm-name /sensord_ch18_asan --no-stdout
```

ThreadSanitizer 压测：

```sh
cmake -B build-tsan -DSENSORCORE_ENABLE_TSAN=ON
cmake --build build-tsan -j2
ctest --test-dir build-tsan --output-on-failure
build-tsan/ring_buffer_stress --iterations 50000
```

在当前 sandbox 中，LeakSanitizer 不能在现有 ptrace 行为下运行，所以 ASan 命令使用 `ASAN_OPTIONS=detect_leaks=0`。内存泄漏检查由 valgrind 覆盖。

## 练习到的系统调用

文件和 fd 管理：

```text
open, read, write, close, dup2, fcntl, stat, rename, unlink
```

进程和信号处理：

```text
fork, exec, wait, waitpid, sigaction, kill, setsid, chdir, umask
```

管道和事件循环：

```text
pipe, pipe2, epoll_create1, epoll_ctl, epoll_wait
```

Unix domain socket：

```text
socket, bind, listen, accept, accept4, connect, send
```

共享内存和内存映射：

```text
shm_open, ftruncate, mmap, munmap, shm_unlink
```

线程/进程同步：

```text
pthread_mutexattr_init, pthread_mutexattr_setpshared, pthread_mutex_init,
pthread_mutex_lock, pthread_mutex_unlock, pthread_condattr_init,
pthread_condattr_setpshared, pthread_cond_init, pthread_cond_wait,
pthread_cond_signal, pthread_cond_broadcast
```
