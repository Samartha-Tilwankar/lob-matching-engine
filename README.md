# Nanosecond Limit Order Book & Matching Engine (C++20)

Zero-allocation C++20 price-time priority limit order book (LOB) and matching engine engineered for mechanical sympathy in electronic markets.

## Core Architecture
- **Zero-Allocation Hot Path (`include/slab_pool.hpp`):** Fixed-capacity contiguous slab pool with an O(1) intrusive index free-list—eliminating `malloc`/`free` jitter.
- **Cache-Line-Aligned Intrusive Lists (`include/order_book.hpp`):** `alignas(64)` order nodes linked via 32-bit pool indices inside flat price-level arrays, supporting O(1) insert, O(1) cancel via direct ID lookup, and FIFO-preserving size reductions.
- **2-Level 64-Bit Price Bitmap (`PriceBitmap`):** Uses C++20 `<bit>` intrinsics (`std::countr_zero` / `std::countl_zero`) for O(1) best-bid and best-ask discovery across dense tick ranges.
- **Lock-Free SPSC Ring Buffer (`include/spsc_ring_buffer.hpp`):** `alignas(64)` isolated `head_`/`tail_` atomics with cached shadow indices to eliminate MESI cache-line false sharing across producer/consumer cores.
- **Binary ITCH Replayer & Latency Histogram (`include/itch_protocol.hpp`, `include/latency_histogram.hpp`):** Deterministic 32-byte packed burst generator with p50/p90/p99/p99.9 latency reporting.

## Build & Run
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/lob_benchmark
```
