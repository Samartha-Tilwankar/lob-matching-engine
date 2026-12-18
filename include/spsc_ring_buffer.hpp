#pragma once

#include <atomic>
#include <cstddef>
#include <new>
#include <type_traits>
#include <vector>

namespace lob {

/// Cache-line size on modern x86_64 / ARM64 architectures.
inline constexpr std::size_t kCacheLineSize = 64;

/// Lock-free Single-Producer Single-Consumer (SPSC) bounded ring buffer.
///
/// Key mechanical-sympathy optimizations:
///   1. Capacity is a power of two so index wrap-around is a single bitmask (& mask_).
///   2. Producer and consumer atomics sit on isolated 64-byte cache lines to eliminate
///      MESI false-sharing stalls between cores.
///   3. Each side maintains a non-atomic cached shadow copy of the remote index,
///      avoiding cross-core acquire loads unless the local view appears full/empty.
template <typename T>
class SpscRingBuffer {
  static_assert(std::is_trivially_copyable_v<T>,
                "SpscRingBuffer requires trivially copyable message types");

 public:
  explicit SpscRingBuffer(std::size_t capacity_pow2)
      : capacity_(round_up_pow2(capacity_pow2)),
        mask_(capacity_ - 1),
        buffer_(capacity_) {}

  SpscRingBuffer(const SpscRingBuffer&) = delete;
  SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

  /// Non-blocking push called exclusively by the producer thread.
  [[nodiscard]] bool try_push(const T& item) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) & mask_;

    if (next == cached_tail_) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      if (next == cached_tail_) {
        return false;  // Buffer is full
      }
    }

    buffer_[head] = item;
    head_.store(next, std::memory_order_release);
    return true;
  }

  /// Non-blocking pop called exclusively by the consumer thread.
  [[nodiscard]] bool try_pop(T& out) noexcept {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);

    if (tail == cached_head_) {
      cached_head_ = head_.load(std::memory_order_acquire);
      if (tail == cached_head_) {
        return false;  // Buffer is empty
      }
    }

    out = buffer_[tail];
    tail_.store((tail + 1) & mask_, std::memory_order_release);
    return true;
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_ - 1; }

  [[nodiscard]] bool empty() const noexcept {
    return head_.load(std::memory_order_acquire) ==
           tail_.load(std::memory_order_acquire);
  }

 private:
  static std::size_t round_up_pow2(std::size_t n) noexcept {
    if (n < 2) return 2;
    std::size_t p = 1;
    while (p < n) p <<= 1;
    return p;
  }

  const std::size_t capacity_;
  const std::size_t mask_;
  std::vector<T> buffer_;

  alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
  std::size_t cached_tail_{0};

  alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
  std::size_t cached_head_{0};
};

}  // namespace lob
