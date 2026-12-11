#pragma once

#include <memory>

template <typename T>
class SPSCQueue
{
  private:
    uint32_t capacity;
    std::unique_ptr<T[]> buffer;

  public:
    explicit SPSCQueue(uint32_t capacity) : capacity(capacity)
    {
        buffer = std::make_unique<T[]>(capacity);
    };
    ~SPSCQueue() = default;

    // Add your member functions and data members here
};
