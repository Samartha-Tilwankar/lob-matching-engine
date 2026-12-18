#include <cassert>
#include <iostream>
#include <thread>
#include <vector>

#include "itch_protocol.hpp"
#include "order_book.hpp"
#include "spsc_ring_buffer.hpp"

void test_price_time_priority() {
  lob::OrderBook book(1024, 1024, 1024);
  std::vector<lob::TradeEvent> trades;
  auto cb = [&](const lob::TradeEvent& t) { trades.push_back(t); };

  // Two resting asks at 100 (FIFO: id=1 then id=2), plus one at 101 (id=3)
  book.add_limit_order(1, lob::Side::Sell, 100, 50, 1, lob::TimeInForce::GTC, cb);
  book.add_limit_order(2, lob::Side::Sell, 100, 75, 2, lob::TimeInForce::GTC, cb);
  book.add_limit_order(3, lob::Side::Sell, 101, 40, 3, lob::TimeInForce::GTC, cb);

  assert(book.best_ask() == 100);
  assert(book.ask_qty_at(100) == 125);

  // Aggressive buy at 101 for 140 sweeps 50 from #1, 75 from #2, 15 from #3
  book.add_limit_order(4, lob::Side::Buy, 101, 140, 4, lob::TimeInForce::GTC, cb);

  assert(trades.size() == 3);
  assert(trades[0].passive_id == 1 && trades[0].qty == 50 && trades[0].price == 100);
  assert(trades[1].passive_id == 2 && trades[1].qty == 75 && trades[1].price == 100);
  assert(trades[2].passive_id == 3 && trades[2].qty == 15 && trades[2].price == 101);
  assert(book.best_ask() == 101);
  assert(book.ask_qty_at(101) == 25);
  assert(!book.best_bid().has_value());
}

void test_cancel_and_modify() {
  lob::OrderBook book(1024, 1024, 1024);
  std::vector<lob::TradeEvent> trades;
  auto cb = [&](const lob::TradeEvent& t) { trades.push_back(t); };

  book.add_limit_order(10, lob::Side::Buy, 200, 100, 1, lob::TimeInForce::GTC, cb);
  book.add_limit_order(11, lob::Side::Buy, 200, 50, 2, lob::TimeInForce::GTC, cb);
  assert(book.best_bid() == 200);
  assert(book.bid_qty_at(200) == 150);

  // In-place size reduction preserves FIFO priority
  assert(book.modify_order(10, 200, 60, 3, cb));
  assert(book.bid_qty_at(200) == 110);

  // Sell 60 hits #10 first (confirming FIFO was preserved)
  book.add_limit_order(12, lob::Side::Sell, 200, 60, 4, lob::TimeInForce::IOC, cb);
  assert(trades.size() == 1 && trades[0].passive_id == 10 && trades[0].qty == 60);
  assert(book.bid_qty_at(200) == 50);

  // Cancel remaining #11 clears best bid
  assert(book.cancel_order(11));
  assert(!book.best_bid().has_value());
  assert(!book.cancel_order(11));  // Idempotent double-cancel returns false
}

void test_ioc_does_not_rest() {
  lob::OrderBook book(1024, 1024, 1024);
  std::vector<lob::TradeEvent> trades;
  auto cb = [&](const lob::TradeEvent& t) { trades.push_back(t); };

  book.add_limit_order(1, lob::Side::Sell, 500, 20, 1, lob::TimeInForce::GTC, cb);
  book.add_limit_order(2, lob::Side::Buy, 500, 100, 2, lob::TimeInForce::IOC, cb);

  assert(trades.size() == 1 && trades[0].qty == 20);
  assert(!book.best_ask().has_value());
  assert(!book.best_bid().has_value());
  assert(book.active_orders() == 0);
}

void test_spsc_ring_buffer_concurrency() {
  constexpr std::uint64_t kCount = 200'000;
  lob::SpscRingBuffer<std::uint64_t> ring(1024);
  std::uint64_t checksum = 0;

  std::thread prod([&]() {
    for (std::uint64_t i = 1; i <= kCount; ++i) {
      while (!ring.try_push(i)) {}
    }
  });
  std::thread cons([&]() {
    std::uint64_t val = 0;
    for (std::uint64_t i = 1; i <= kCount; ++i) {
      while (!ring.try_pop(val)) {}
      assert(val == i);
      checksum += val;
    }
  });
  prod.join();
  cons.join();

  const std::uint64_t expected = kCount * (kCount + 1) / 2;
  assert(checksum == expected);
}

int main() {
  test_price_time_priority();
  test_cancel_and_modify();
  test_ioc_does_not_rest();
  test_spsc_ring_buffer_concurrency();
  std::cout << "ALL LOB MATCHING ENGINE UNIT TESTS PASSED\n";
  return 0;
}
