#ifndef SENSORCORE_SAMPLER_H
#define SENSORCORE_SAMPLER_H

#include "sensorcore/RingBuffer.h"
#include "sensorcore/Sensor.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

namespace sensorcore
{

// 后台采样器：定期从多个 ISensorSource 采样并写入 RingBuffer。
class Sampler
{
public:
    // sources 的所有权转入采样器，buffer 由调用者保证生命周期更长。
    Sampler(std::vector<std::unique_ptr<ISensorSource>> sources,
            RingBuffer<Reading>& buffer,
            std::chrono::milliseconds interval);

    // 析构时停止后台线程。
    ~Sampler();

    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;

    // 同步执行一次所有数据源采样。
    void sample_once();

    // 启动后台采样线程；重复调用不会重复启动。
    void start();

    // 请求停止并 join 后台线程。
    void stop();

    // 返回采样线程是否处于运行状态。
    bool running() const noexcept;

private:
    // 后台线程入口，按 interval_ 循环调用 sample_once。
    void run_loop();

    std::vector<std::unique_ptr<ISensorSource>> sources_;
    RingBuffer<Reading>& buffer_;
    std::chrono::milliseconds interval_;
    std::atomic<bool> running_;
    std::thread worker_;
};

} // namespace sensorcore

#endif // SENSORCORE_SAMPLER_H
