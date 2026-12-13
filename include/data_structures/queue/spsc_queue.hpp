#pragma once

#include <atomic>
#include <bit>
#include <cstdint>
#include <memory>
#include <utility>

template <typename T>
class SPSCQueue
{
  private:
    const uint32_t capacity_;
    const uint32_t mask_;
    std::unique_ptr<T[]> buffer_;

    // consumers cache line
    alignas(64) std::atomic<uint32_t> front_{0};
    uint32_t rear_cached_{0};

    // producers cache line
    alignas(64) std::atomic<uint32_t> rear_{0};
    uint32_t front_cached_{0};

    template <typename U>
    bool push_impl(U&& val)
    {
        const uint32_t r = rear_.load(std::memory_order_relaxed);
        if (r - front_cached_ == capacity_)
        {
            front_cached_ = front_.load(std::memory_order_acquire);
            if (r - front_cached_ == capacity_)
                return false;
        }
        buffer_[r & mask_] = std::forward<U>(val);
        rear_.store(r + 1, std::memory_order_release);
        return true;
    }

  public:
    explicit SPSCQueue(uint32_t capacity)
        : capacity_(capacity),
          mask_(std::bit_ceil(capacity > 0 ? capacity : 1u) - 1)
    {
        buffer_ = std::make_unique<T[]>(mask_ + 1);
    }
    ~SPSCQueue() = default;

    bool empty() const noexcept
    {
        return front_.load(std::memory_order_acquire) ==
               rear_.load(std::memory_order_acquire);
    }

    bool full() const noexcept
    {
        return (rear_.load(std::memory_order_acquire) -
                front_.load(std::memory_order_acquire)) == capacity_;
    }

    // R Value overload for push
    bool try_push(T&& val)
    {
        return push_impl(std::move(val));
    }

    // L value overload for push, using const works for both L values
    bool try_push(const T& val)
    {
        return push_impl(val);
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
        val = std::move(buffer_[f & mask_]);
        front_.store(f + 1, std::memory_order_release);
        return true;
    }
};
