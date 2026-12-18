#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

namespace lob {

struct LatencySummary {
  double p50_ns{0.0};
  double p90_ns{0.0};
  double p99_ns{0.0};
  double p999_ns{0.0};
  double max_ns{0.0};
  double throughput_ops_sec{0.0};
};

class LatencyHistogram {
 public:
  explicit LatencyHistogram(std::size_t reserve_samples = 100000) {
    samples_ns_.reserve(reserve_samples);
  }

  void record(std::uint64_t ns) { samples_ns_.push_back(ns); }

  [[nodiscard]] LatencySummary summarize(double total_elapsed_sec) const {
    LatencySummary s{};
    if (samples_ns_.empty()) return s;

    std::vector<std::uint64_t> sorted = samples_ns_;
    std::sort(sorted.begin(), sorted.end());

    auto pct = [&](double p) -> double {
      const std::size_t idx =
          static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1));
      return static_cast<double>(sorted[idx]);
    };

    s.p50_ns = pct(0.50);
    s.p90_ns = pct(0.90);
    s.p99_ns = pct(0.99);
    s.p999_ns = pct(0.999);
    s.max_ns = static_cast<double>(sorted.back());
    s.throughput_ops_sec =
        total_elapsed_sec > 0.0
            ? static_cast<double>(sorted.size()) / total_elapsed_sec
            : 0.0;
    return s;
  }

  static void print(const LatencySummary& s, std::size_t trades) {
    std::cout << std::fixed << std::setprecision(1)
              << "=== LOB Matching Engine Benchmark ===\n"
              << "  p50 latency  : " << s.p50_ns << " ns\n"
              << "  p90 latency  : " << s.p90_ns << " ns\n"
              << "  p99 latency  : " << s.p99_ns << " ns\n"
              << "  p99.9 latency: " << s.p999_ns << " ns\n"
              << "  max latency  : " << s.max_ns << " ns\n"
              << "  throughput   : " << (s.throughput_ops_sec / 1e6) << " M ops/sec\n"
              << "  trades matched: " << trades << "\n";
  }

 private:
  std::vector<std::uint64_t> samples_ns_;
};

}  // namespace lob
