#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

template <typename T>
class SPSCQueue
{
  private:
    uint32_t capacity;
    std::unique_ptr<T[]> buffer;
    std::atomic<uint32_t> front{0};
    std::atomic<uint32_t> rear{0};

  public:
    explicit SPSCQueue(uint32_t capacity) : capacity(capacity + 1)
    {
        buffer = std::make_unique<T[]>(this->capacity);
    };
    ~SPSCQueue() = default;

    bool empty()
    {
        return front == rear;
    }

    bool full()
    {
        return (rear + 1) % capacity == front;
    }

    bool try_push(T val)
    {
        if (full())
        {
            return false;
        }
        buffer[rear] = val;
        rear = (rear + 1) % capacity;
        return true;
    }

    T try_pop()
    {
        if (empty())
        {
            return {};
        }
        T val = buffer[front];
        front = (front + 1) % capacity;
        return val;
    }
};
