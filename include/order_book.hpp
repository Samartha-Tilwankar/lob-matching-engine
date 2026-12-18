#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>

#include "slab_pool.hpp"

namespace lob {

using OrderId = std::uint64_t;
using PriceTick = std::uint32_t;  // Integer tick index in [0, num_ticks)
using Quantity = std::uint32_t;
using Timestamp = std::uint64_t;

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };
enum class TimeInForce : std::uint8_t { GTC = 0, IOC = 1 };

/// Cache-line-aligned intrusive order node stored in SlabPool.
struct alignas(64) OrderNode {
  OrderId id{0};
  PriceTick price{0};
  Quantity qty{0};
  Quantity remaining{0};
  Timestamp timestamp{0};
  Side side{Side::Buy};
  std::uint32_t prev{SlabPool<OrderNode>::kNullIndex};
  std::uint32_t next{SlabPool<OrderNode>::kNullIndex};
  bool active{false};
};

/// Trade execution emitted by the matching engine.
struct TradeEvent {
  OrderId aggressive_id{0};
  OrderId passive_id{0};
  PriceTick price{0};
  Quantity qty{0};
  Side aggressor_side{Side::Buy};
  Timestamp timestamp{0};
};

/// O(1) price-level queue using intrusive doubly-linked list indices.
struct PriceLevel {
  std::uint32_t head{SlabPool<OrderNode>::kNullIndex};
  std::uint32_t tail{SlabPool<OrderNode>::kNullIndex};
  std::uint64_t total_qty{0};
  std::uint32_t order_count{0};

  [[nodiscard]] bool empty() const noexcept { return order_count == 0; }
};

/// Two-level 64-bit bitmap index for O(1) best bid (highest set bit)
/// and best ask (lowest set bit) lookup across up to 64 * 64 * 64 = 262,144 ticks.
class PriceBitmap {
 public:
  explicit PriceBitmap(std::size_t num_ticks)
      : num_ticks_(num_ticks),
        l1_((num_ticks + 63) / 64, 0ULL),
        l0_((l1_.size() + 63) / 64, 0ULL) {}

  void set(PriceTick tick) noexcept {
    const std::size_t w1 = tick >> 6;
    const std::size_t b1 = tick & 63;
    l1_[w1] |= (1ULL << b1);
    l0_[w1 >> 6] |= (1ULL << (w1 & 63));
  }

  void clear(PriceTick tick) noexcept {
    const std::size_t w1 = tick >> 6;
    const std::size_t b1 = tick & 63;
    l1_[w1] &= ~(1ULL << b1);
    if (l1_[w1] == 0ULL) {
      l0_[w1 >> 6] &= ~(1ULL << (w1 & 63));
    }
  }

  /// Lowest active tick >= min_tick (used for Best Ask).
  [[nodiscard]] std::optional<PriceTick> lowest() const noexcept {
    for (std::size_t i0 = 0; i0 < l0_.size(); ++i0) {
      if (l0_[i0] != 0ULL) {
        const std::size_t b0 = static_cast<std::size_t>(std::countr_zero(l0_[i0]));
        const std::size_t w1 = (i0 << 6) + b0;
        const std::size_t b1 = static_cast<std::size_t>(std::countr_zero(l1_[w1]));
        return static_cast<PriceTick>((w1 << 6) + b1);
      }
    }
    return std::nullopt;
  }

  /// Highest active tick (used for Best Bid).
  [[nodiscard]] std::optional<PriceTick> highest() const noexcept {
    for (std::size_t i0 = l0_.size(); i0-- > 0;) {
      if (l0_[i0] != 0ULL) {
        const std::size_t b0 = 63U - static_cast<std::size_t>(std::countl_zero(l0_[i0]));
        const std::size_t w1 = (i0 << 6) + b0;
        const std::size_t b1 = 63U - static_cast<std::size_t>(std::countl_zero(l1_[w1]));
        return static_cast<PriceTick>((w1 << 6) + b1);
      }
    }
    return std::nullopt;
  }

 private:
  std::size_t num_ticks_;
  std::vector<std::uint64_t> l1_;
  std::vector<std::uint64_t> l0_;
};

/// Zero-allocation C++20 Price-Time Priority Limit Order Book & Matching Engine.
class OrderBook {
 public:
  static constexpr std::uint32_t kNull = SlabPool<OrderNode>::kNullIndex;

  /// @param num_ticks   Dense price grid size (e.g., 65536 ticks).
  /// @param max_orders  Pre-allocated slab pool capacity.
  /// @param max_order_id Direct-indexed order lookup table size (O(1) cancel/modify).
  OrderBook(std::size_t num_ticks, std::size_t max_orders, std::size_t max_order_id)
      : num_ticks_(num_ticks),
        pool_(max_orders),
        bids_(num_ticks),
        asks_(num_ticks),
        bid_bitmap_(num_ticks),
        ask_bitmap_(num_ticks),
        id_to_slot_(max_order_id, kNull) {}

  /// Submit a limit order (GTC or IOC) and emit all resulting TradeEvents.
  template <typename TradeCallback>
  void add_limit_order(OrderId id, Side side, PriceTick price, Quantity qty,
                       Timestamp ts, TimeInForce tif, TradeCallback&& on_trade) {
    assert(price < num_ticks_);
    assert(id < id_to_slot_.size());
    if (qty == 0) return;

    Quantity remaining = qty;

    // 1. Match aggressively against the opposite side (Price-Time Priority).
    if (side == Side::Buy) {
      while (remaining > 0) {
        auto best_ask = ask_bitmap_.lowest();
        if (!best_ask.has_value() || *best_ask > price) break;
        remaining = match_level(id, side, *best_ask, remaining, ts,
                                asks_[*best_ask], ask_bitmap_, on_trade);
      }
    } else {
      while (remaining > 0) {
        auto best_bid = bid_bitmap_.highest();
        if (!best_bid.has_value() || *best_bid < price) break;
        remaining = match_level(id, side, *best_bid, remaining, ts,
                                bids_[*best_bid], bid_bitmap_, on_trade);
      }
    }

    // 2. Rest unfilled quantity on the book if GTC.
    if (remaining > 0 && tif == TimeInForce::GTC) {
      const std::uint32_t slot = pool_.allocate();
      assert(slot != kNull && "SlabPool exhausted");
      OrderNode& node = pool_.get(slot);
      node.id = id;
      node.price = price;
      node.qty = qty;
      node.remaining = remaining;
      node.timestamp = ts;
      node.side = side;
      node.prev = kNull;
      node.next = kNull;
      node.active = true;

      id_to_slot_[id] = slot;

      auto& levels = (side == Side::Buy) ? bids_ : asks_;
      auto& bitmap = (side == Side::Buy) ? bid_bitmap_ : ask_bitmap_;
      append_to_level(levels[price], bitmap, price, slot, remaining);
    }
  }

  /// Cancel an active resting order in O(1) time.
  bool cancel_order(OrderId id) noexcept {
    if (id >= id_to_slot_.size()) return false;
    const std::uint32_t slot = id_to_slot_[id];
    if (slot == kNull) return false;

    OrderNode& node = pool_.get(slot);
    auto& levels = (node.side == Side::Buy) ? bids_ : asks_;
    auto& bitmap = (node.side == Side::Buy) ? bid_bitmap_ : ask_bitmap_;

    unlink_from_level(levels[node.price], bitmap, node.price, slot);
    node.active = false;
    id_to_slot_[id] = kNull;
    pool_.deallocate(slot);
    return true;
  }

  /// Modify an existing order's quantity (in-place if reducing size, preserving time priority;
  /// cancel-replace if increasing size or changing price).
  template <typename TradeCallback>
  bool modify_order(OrderId id, PriceTick new_price, Quantity new_qty,
                    Timestamp ts, TradeCallback&& on_trade) {
    if (id >= id_to_slot_.size()) return false;
    const std::uint32_t slot = id_to_slot_[id];
    if (slot == kNull) return false;

    OrderNode& node = pool_.get(slot);
    if (new_qty == 0) {
      return cancel_order(id);
    }

    // In-place size reduction preserves FIFO time priority.
    if (new_price == node.price && new_qty <= node.remaining) {
      const Quantity diff = node.remaining - new_qty;
      auto& levels = (node.side == Side::Buy) ? bids_ : asks_;
      levels[node.price].total_qty -= diff;
      node.remaining = new_qty;
      node.qty = new_qty;
      return true;
    }

    // Price change or size increase loses time priority -> cancel & re-add.
    const Side side = node.side;
    cancel_order(id);
    add_limit_order(id, side, new_price, new_qty, ts, TimeInForce::GTC, on_trade);
    return true;
  }

  [[nodiscard]] std::optional<PriceTick> best_bid() const noexcept {
    return bid_bitmap_.highest();
  }

  [[nodiscard]] std::optional<PriceTick> best_ask() const noexcept {
    return ask_bitmap_.lowest();
  }

  [[nodiscard]] std::uint64_t bid_qty_at(PriceTick price) const noexcept {
    return bids_[price].total_qty;
  }

  [[nodiscard]] std::uint64_t ask_qty_at(PriceTick price) const noexcept {
    return asks_[price].total_qty;
  }

  [[nodiscard]] std::size_t active_orders() const noexcept {
    return pool_.active();
  }

 private:
  void append_to_level(PriceLevel& lvl, PriceBitmap& bmp, PriceTick price,
                       std::uint32_t slot, Quantity qty) noexcept {
    OrderNode& node = pool_.get(slot);
    node.prev = lvl.tail;
    node.next = kNull;
    if (lvl.tail != kNull) {
      pool_.get(lvl.tail).next = slot;
    } else {
      lvl.head = slot;
      bmp.set(price);
    }
    lvl.tail = slot;
    lvl.total_qty += qty;
    ++lvl.order_count;
  }

  void unlink_from_level(PriceLevel& lvl, PriceBitmap& bmp, PriceTick price,
                         std::uint32_t slot) noexcept {
    OrderNode& node = pool_.get(slot);
    if (node.prev != kNull) {
      pool_.get(node.prev).next = node.next;
    } else {
      lvl.head = node.next;
    }
    if (node.next != kNull) {
      pool_.get(node.next).prev = node.prev;
    } else {
      lvl.tail = node.prev;
    }
    lvl.total_qty -= node.remaining;
    --lvl.order_count;
    if (lvl.order_count == 0) {
      bmp.clear(price);
    }
  }

  template <typename TradeCallback>
  Quantity match_level(OrderId agg_id, Side agg_side, PriceTick level_price,
                       Quantity remaining, Timestamp ts, PriceLevel& lvl,
                       PriceBitmap& bmp, TradeCallback&& on_trade) {
    while (remaining > 0 && lvl.head != kNull) {
      const std::uint32_t passive_slot = lvl.head;
      OrderNode& passive = pool_.get(passive_slot);
      const Quantity fill = std::min(remaining, passive.remaining);

      on_trade(TradeEvent{agg_id, passive.id, level_price, fill, agg_side, ts});

      remaining -= fill;
      passive.remaining -= fill;
      lvl.total_qty -= fill;

      if (passive.remaining == 0) {
        const OrderId filled_id = passive.id;
        lvl.head = passive.next;
        if (lvl.head != kNull) {
          pool_.get(lvl.head).prev = kNull;
        } else {
          lvl.tail = kNull;
        }
        --lvl.order_count;
        passive.active = false;
        id_to_slot_[filled_id] = kNull;
        pool_.deallocate(passive_slot);
      }
    }
    if (lvl.order_count == 0) {
      bmp.clear(level_price);
    }
    return remaining;
  }

  std::size_t num_ticks_;
  SlabPool<OrderNode> pool_;
  std::vector<PriceLevel> bids_;
  std::vector<PriceLevel> asks_;
  PriceBitmap bid_bitmap_;
  PriceBitmap ask_bitmap_;
  std::vector<std::uint32_t> id_to_slot_;
};

}  // namespace lob
