#include <chrono>
#include <iostream>
#include <thread>

#include "itch_protocol.hpp"
#include "latency_histogram.hpp"
#include "order_book.hpp"
#include "spsc_ring_buffer.hpp"

int main() {
  using Clock = std::chrono::steady_clock;

  constexpr std::size_t kNumMessages = 500'000;
  constexpr std::size_t kNumTicks = 65'536;

  auto messages = lob::generate_synthetic_burst(kNumMessages, 10'000, 42);
  lob::OrderBook book(kNumTicks, kNumMessages, kNumMessages + 16);
  lob::LatencyHistogram hist(kNumMessages);

  std::size_t trade_count = 0;
  auto on_trade = [&](const lob::TradeEvent&) { ++trade_count; };

  // 1. Single-thread hot-path latency benchmark
  const auto t_start = Clock::now();
  for (const auto& msg : messages) {
    const auto op_t0 = Clock::now();
    switch (msg.type) {
      case lob::MsgType::Add:
        book.add_limit_order(msg.order_id, msg.side, msg.price, msg.qty,
                             msg.timestamp, msg.tif, on_trade);
        break;
      case lob::MsgType::Cancel:
        book.cancel_order(msg.order_id);
        break;
      case lob::MsgType::Modify:
        book.modify_order(msg.order_id, msg.price, msg.qty, msg.timestamp, on_trade);
        break;
    }
    const auto op_t1 = Clock::now();
    hist.record(static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(op_t1 - op_t0).count()));
  }
  const auto t_end = Clock::now();
  const double elapsed_sec = std::chrono::duration<double>(t_end - t_start).count();

  lob::LatencyHistogram::print(hist.summarize(elapsed_sec), trade_count);

  // 2. Two-thread SPSC Ring Buffer -> Matching Engine pipeline benchmark
  lob::SpscRingBuffer<lob::ItchMessage> ring(1 << 16);
  lob::OrderBook spsc_book(kNumTicks, kNumMessages, kNumMessages + 16);
  std::size_t spsc_trades = 0;

  const auto p_t0 = Clock::now();
  std::thread producer([&]() {
    for (const auto& msg : messages) {
      while (!ring.try_push(msg)) {
        // spin-wait on full ring
      }
    }
  });

  std::thread consumer([&]() {
    std::size_t processed = 0;
    lob::ItchMessage msg{};
    auto count_trade = [&](const lob::TradeEvent&) { ++spsc_trades; };
    while (processed < kNumMessages) {
      if (ring.try_pop(msg)) {
        switch (msg.type) {
          case lob::MsgType::Add:
            spsc_book.add_limit_order(msg.order_id, msg.side, msg.price, msg.qty,
                                      msg.timestamp, msg.tif, count_trade);
            break;
          case lob::MsgType::Cancel:
            spsc_book.cancel_order(msg.order_id);
            break;
          case lob::MsgType::Modify:
            spsc_book.modify_order(msg.order_id, msg.price, msg.qty, msg.timestamp,
                                   count_trade);
            break;
        }
        ++processed;
      }
    }
  });

  producer.join();
  consumer.join();
  const auto p_t1 = Clock::now();
  const double p_sec = std::chrono::duration<double>(p_t1 - p_t0).count();

  std::cout << "\n=== SPSC Lock-Free Pipeline Benchmark ===\n"
            << "  messages   : " << kNumMessages << "\n"
            << "  throughput : " << (static_cast<double>(kNumMessages) / p_sec / 1e6)
            << " M msgs/sec\n"
            << "  trades     : " << spsc_trades << " (deterministic match: "
            << (spsc_trades == trade_count ? "PASS" : "FAIL") << ")\n";
  return 0;
}
