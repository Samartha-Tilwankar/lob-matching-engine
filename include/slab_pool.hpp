#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lob {

/// Fixed-capacity O(1) slab allocator using an intrusive index free-list.
///
/// Guarantees zero heap allocations (`malloc`/`free`) on the matching hot path.
/// All slots live in a single contiguous vector for spatial cache locality.
template <typename T>
class SlabPool {
 public:
  static constexpr std::uint32_t kNullIndex = UINT32_MAX;

  explicit SlabPool(std::size_t capacity)
      : storage_(capacity), next_free_(capacity), capacity_(capacity) {
    assert(capacity > 0 && capacity < kNullIndex);
    for (std::size_t i = 0; i + 1 < capacity; ++i) {
      next_free_[i] = static_cast<std::uint32_t>(i + 1);
    }
    next_free_[capacity - 1] = kNullIndex;
    free_head_ = 0;
  }

  SlabPool(const SlabPool&) = delete;
  SlabPool& operator=(const SlabPool&) = delete;

  /// Allocate a slot in O(1) time. Returns kNullIndex if pool is exhausted.
  [[nodiscard]] std::uint32_t allocate() noexcept {
    if (free_head_ == kNullIndex) {
      return kNullIndex;
    }
    const std::uint32_t idx = free_head_;
    free_head_ = next_free_[idx];
    ++active_count_;
    return idx;
  }

  /// Return a slot to the free-list in O(1) time.
  void deallocate(std::uint32_t idx) noexcept {
    assert(idx < capacity_);
    next_free_[idx] = free_head_;
    free_head_ = idx;
    --active_count_;
  }

  [[nodiscard]] T& get(std::uint32_t idx) noexcept { return storage_[idx]; }
  [[nodiscard]] const T& get(std::uint32_t idx) const noexcept { return storage_[idx]; }

  [[nodiscard]] std::size_t active() const noexcept { return active_count_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

 private:
  std::vector<T> storage_;
  std::vector<std::uint32_t> next_free_;
  std::size_t capacity_{0};
  std::uint32_t free_head_{kNullIndex};
  std::size_t active_count_{0};
};

}  // namespace lob
