#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

// IO 线程 -> 录制/消费线程的有界队列。满时丢弃而不是阻塞 IO 线程；
// 丢弃计数由调用方并入 FeedStats。
namespace qft::market {

template <class T>
class BoundedQueue {
 public:
  explicit BoundedQueue(std::size_t capacity) : buffer_(capacity ? capacity : 1) {
    capacity_ = buffer_.size();
  }

  bool try_push(const T& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (size_ == capacity_) {
      ++dropped_;
      return false;
    }
    buffer_[(head_ + size_) % capacity_] = value;
    ++size_;
    not_empty_.notify_one();
    return true;
  }

  std::optional<T> wait_pop() {
    std::unique_lock<std::mutex> lock(mutex_);
    not_empty_.wait(lock, [this] { return size_ != 0 || closed_; });
    if (size_ == 0) return std::nullopt;
    T value = buffer_[head_];
    head_ = (head_ + 1) % capacity_;
    --size_;
    return value;
  }

  // 带超时的 pop：超时返回 nullopt 但队列未关闭，调用方据此触发定时 flush。
  // close() 后仍先把 buffer 里剩余的 tick 吐完，再返回 nullopt（排空语义）。
  enum class PopStatus { Value, Timeout, Closed };
  PopStatus wait_pop_for(std::chrono::milliseconds timeout, T* out) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!not_empty_.wait_for(lock, timeout, [this] { return size_ != 0 || closed_; })) {
      return PopStatus::Timeout;
    }
    if (size_ == 0) return PopStatus::Closed;
    *out = buffer_[head_];
    head_ = (head_ + 1) % capacity_;
    --size_;
    return PopStatus::Value;
  }

  void close() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      closed_ = true;
    }
    not_empty_.notify_all();
  }

  std::size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return size_;
  }

  std::uint64_t dropped() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return dropped_;
  }

 private:
  std::vector<T> buffer_;
  std::size_t capacity_ = 1;
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  bool closed_ = false;
  std::uint64_t dropped_ = 0;
  mutable std::mutex mutex_;
  std::condition_variable not_empty_;
};

}  // namespace qft::market
