#pragma once

#include <cstdint>
#include <random>
#include <vector>

#include "order_book.hpp"

namespace lob {

enum class MsgType : std::uint8_t { Add = 1, Cancel = 2, Modify = 3 };

/// Packed fixed-width ITCH-style binary market data message (32 bytes).
struct alignas(32) ItchMessage {
  MsgType type{MsgType::Add};
  Side side{Side::Buy};
  TimeInForce tif{TimeInForce::GTC};
  std::uint8_t reserved{0};
  PriceTick price{0};
  Quantity qty{0};
  OrderId order_id{0};
  Timestamp timestamp{0};
};

static_assert(sizeof(ItchMessage) == 32, "ItchMessage must be exactly 32 bytes");

/// Deterministic synthetic ITCH burst generator for reproducible benchmarks.
inline std::vector<ItchMessage> generate_synthetic_burst(
    std::size_t num_messages, PriceTick mid_tick = 10000, std::uint64_t seed = 42) {
  std::mt19937_64 rng(seed);
  std::normal_distribution<double> price_offset(0.0, 6.0);
  std::uniform_int_distribution<Quantity> qty_dist(1, 500);
  std::uniform_int_distribution<int> action_dist(0, 99);

  std::vector<ItchMessage> msgs;
  msgs.reserve(num_messages);

  std::vector<OrderId> live_ids;
  live_ids.reserve(num_messages / 2);
  OrderId next_id = 1;

  for (std::size_t i = 0; i < num_messages; ++i) {
    const int action = action_dist(rng);
    ItchMessage m{};
    m.timestamp = static_cast<Timestamp>(i * 100);

    if (action < 65 || live_ids.empty()) {
      m.type = MsgType::Add;
      m.order_id = next_id++;
      m.side = (action & 1) ? Side::Buy : Side::Sell;
      m.tif = (action < 8) ? TimeInForce::IOC : TimeInForce::GTC;
      const int offset = static_cast<int>(price_offset(rng));
      const int raw_tick = static_cast<int>(mid_tick) +
                           (m.side == Side::Buy ? -std::abs(offset) + 2
                                                : std::abs(offset) - 2);
      m.price = static_cast<PriceTick>(std::clamp(raw_tick, 1, 65000));
      m.qty = qty_dist(rng);
      if (m.tif == TimeInForce::GTC) {
        live_ids.push_back(m.order_id);
      }
    } else if (action < 90) {
      m.type = MsgType::Cancel;
      const std::size_t idx = rng() % live_ids.size();
      m.order_id = live_ids[idx];
      live_ids[idx] = live_ids.back();
      live_ids.pop_back();
    } else {
      m.type = MsgType::Modify;
      const std::size_t idx = rng() % live_ids.size();
      m.order_id = live_ids[idx];
      m.price = static_cast<PriceTick>(
          std::clamp(static_cast<int>(mid_tick) + static_cast<int>(price_offset(rng)),
                     1, 65000));
      m.qty = qty_dist(rng);
    }

    msgs.push_back(m);
  }
  return msgs;
}

}  // namespace lob
