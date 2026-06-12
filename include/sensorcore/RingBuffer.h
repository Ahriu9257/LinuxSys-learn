#ifndef SENSORCORE_RING_BUFFER_H
#define SENSORCORE_RING_BUFFER_H

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace sensorcore
{

// 固定容量线程安全环形缓冲：写满后覆盖最旧元素。
template<typename T>
class RingBuffer
{
public:
    // 创建指定容量的缓冲，容量不能为 0。
    explicit RingBuffer(std::size_t capacity)
        : data_(capacity)
    {
        if (capacity == 0)
        {
            throw std::invalid_argument("RingBuffer capacity must be greater than 0");
        }
    }

    // 写入一条数据；满了就覆盖当前最旧位置。
    void push(const T& value)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        data_[next_] = value;
        next_ = (next_ + 1) % data_.size();
        if (count_ < data_.size())
        {
            ++count_;
        }
    }

    // 返回当前全部数据的拷贝，顺序为从旧到新。
    std::vector<T> snapshot() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return copy_latest_locked(count_);
    }

    // 返回最近 n 条数据的拷贝，顺序为从旧到新。
    std::vector<T> latest(std::size_t n) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return copy_latest_locked(std::min(n, count_));
    }

    // 返回当前已保存的数据条数。
    std::size_t size() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return count_;
    }

    // 返回固定容量；容量初始化后不再变化。
    std::size_t capacity() const noexcept
    {
        return data_.size();
    }

private:
    // 调用者已持锁时复制最近 n 条数据。
    std::vector<T> copy_latest_locked(std::size_t n) const
    {
        std::vector<T> out;
        out.reserve(n);

        const std::size_t first = count_ == data_.size() ? next_ : 0;
        const std::size_t skip = count_ - n;
        for (std::size_t i = skip; i < count_; ++i)
        {
            out.push_back(data_[(first + i) % data_.size()]);
        }
        return out;
    }

    // mutable 允许 const 查询函数内部仍然加锁。
    mutable std::mutex mutex_;
    std::vector<T> data_;

    // next_ 指向下一次写入位置，count_ 是当前有效元素数。
    std::size_t next_ = 0;
    std::size_t count_ = 0;
};

} // namespace sensorcore

#endif // SENSORCORE_RING_BUFFER_H
