#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

template <typename T>
class SPSCQueue
{
  private:
    uint32_t capacity_;
    std::unique_ptr<T[]> buffer_;

    // consumers cache line
    alignas(64) std::atomic<uint32_t> front_{0};
    uint32_t rear_cached_{0};

    // producers cache line
    alignas(64) std::atomic<uint32_t> rear_{0};
    uint32_t front_cached_{0};

  public:
    explicit SPSCQueue(uint32_t capacity) : capacity_(capacity + 1)
    {
        buffer_ = std::make_unique<T[]>(capacity_);
    };
    ~SPSCQueue() = default;

    bool empty() const noexcept
    {
        return front_.load(std::memory_order_acquire) ==
               rear_.load(std::memory_order_acquire);
    }

    bool full() const noexcept
    {
        return (rear_.load(std::memory_order_acquire) + 1) % capacity_ ==
               front_.load(std::memory_order_acquire);
    }

    // R Value overload for push
    bool try_push(T&& val)
    {
        const uint32_t r = rear_.load(std::memory_order_relaxed);
        const uint32_t next_r = (r + 1) % capacity_;
        if (next_r == front_cached_)
        {
            front_cached_ = front_.load(std::memory_order_acquire);
            if (next_r == front_cached_)
                return false;
        }
        buffer_[r] = std::move(val);
        rear_.store(next_r, std::memory_order_release);
        return true;
    }

    // L value overload for push, using const works for both L values
    bool try_push(const T& val)
    {
        const uint32_t r = rear_.load(std::memory_order_relaxed);
        const uint32_t next_r = (r + 1) % capacity_;
        if (next_r == front_cached_)
        {
            front_cached_ = front_.load(std::memory_order_acquire);
            if (next_r == front_cached_)
                return false;
        }
        buffer_[r] = val;
        rear_.store(next_r, std::memory_order_release);
        return true;
    }

    bool try_pop(T& val)
    {
        const uint32_t f = front_.load(std::memory_order_relaxed);
        if (f == rear_cached_)
        {
            rear_cached_ = rear_.load(std::memory_order_acquire);
            if (f == rear_cached_)
                return false;
        }
        val = std::move(buffer_[f]);
        front_.store((f + 1) % capacity_, std::memory_order_release);
        return true;
    }
};
