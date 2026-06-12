#include "sensorcore/Sampler.h"

namespace sensorcore
{

// 保存数据源、目标缓冲和采样间隔，线程尚不启动。
Sampler::Sampler(std::vector<std::unique_ptr<ISensorSource>> sources,
                 RingBuffer<Reading>& buffer,
                 std::chrono::milliseconds interval)
    : sources_(std::move(sources)),
      buffer_(buffer),
      interval_(interval),
      running_(false)
{
}

// 析构时确保后台线程已经停止。
Sampler::~Sampler()
{
    stop();
}

// 依次调用所有数据源的 sample，并写入共享环形缓冲。
void Sampler::sample_once()
{
    for (const auto& source : sources_)
    {
        buffer_.push(source->sample());
    }
}

// 启动后台采样线程；已运行时直接返回。
void Sampler::start()
{
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true))
    {
        return;
    }

    worker_ = std::thread(&Sampler::run_loop, this);
}

// 请求后台线程退出，并等待 join 完成。
void Sampler::stop()
{
    running_.store(false);
    if (worker_.joinable())
    {
        worker_.join();
    }
}

// 查询当前运行标志。
bool Sampler::running() const noexcept
{
    return running_.load();
}

// 后台线程主循环：采样一次后睡眠一个间隔。
void Sampler::run_loop()
{
    while (running_.load())
    {
        sample_once();
        std::this_thread::sleep_for(interval_);
    }
}

} // namespace sensorcore
