// baseline bench for the map book.
// generate the whole workload up front, replay it, print msgs/s and latency
// percentiles.
//
// TODO: steady_clock costs about as much as a fast book operation will, need
//       rdtsc for the real numbers
// TODO: pin the thread (linux)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>
#include <vector>

#include "lob/apply.hpp"
#include "lob/map_book.hpp"
#include "lob/types.hpp"
#include "lob/workload.hpp"

namespace {

using Clock = std::chrono::steady_clock;

// counts trades so the optimizer can't throw the matching away. doubles as a
// checksum: every book has to print the same trades/volume for the same seed
struct CountingListener {
  std::uint64_t trades = 0;
  std::uint64_t volume = 0;
  void on_trade(const lob::Trade& t) noexcept {
    ++trades;
    volume += t.qty;
  }
};

std::uint64_t elapsed_ns(Clock::time_point from, Clock::time_point to) {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(to - from).count());
}

// nearest-rank. `sorted` has to be sorted already
std::uint64_t percentile(const std::vector<std::uint64_t>& sorted, double p) {
  const double rank = std::ceil(p * static_cast<double>(sorted.size()));
  const std::size_t index = rank < 1.0 ? 0 : static_cast<std::size_t>(rank) - 1;
  return sorted[std::min(index, sorted.size() - 1)];
}

// how long does it take to just read the clock twice? every latency sample
// below has about this much baked in
std::uint64_t timer_overhead_ns() {
  std::vector<std::uint64_t> deltas(100'000);
  for (std::uint64_t& d : deltas) {
    const auto t0 = Clock::now();
    const auto t1 = Clock::now();
    d = elapsed_ns(t0, t1);
  }
  std::sort(deltas.begin(), deltas.end());
  return percentile(deltas, 0.50);
}

struct ThroughputResult {
  double msgs_per_sec;
  CountingListener totals;
  std::size_t resting_at_end;
};

// time the whole loop with 2 clock reads so there is no per-message overhead
template <typename Book>
ThroughputResult run_throughput(const std::vector<lob::OrderMsg>& msgs,
                                std::size_t warmup) {
  CountingListener listener;
  Book book(listener);
  for (std::size_t i = 0; i < warmup; ++i) lob::apply(book, msgs[i]);

  const auto t0 = Clock::now();
  for (std::size_t i = warmup; i < msgs.size(); ++i) lob::apply(book, msgs[i]);
  const auto t1 = Clock::now();

  const double seconds = static_cast<double>(elapsed_ns(t0, t1)) / 1e9;
  return {static_cast<double>(msgs.size() - warmup) / seconds, listener,
          book.order_count()};
}

// separate pass that times each message on its own. returns sorted ns
template <typename Book>
std::vector<std::uint64_t> run_latency(const std::vector<lob::OrderMsg>& msgs,
                                       std::size_t warmup) {
  CountingListener listener;
  Book book(listener);
  for (std::size_t i = 0; i < warmup; ++i) lob::apply(book, msgs[i]);

  std::vector<std::uint64_t> samples(msgs.size() - warmup);
  for (std::size_t i = warmup; i < msgs.size(); ++i) {
    const auto t0 = Clock::now();
    lob::apply(book, msgs[i]);
    const auto t1 = Clock::now();
    samples[i - warmup] = elapsed_ns(t0, t1);
  }
  std::sort(samples.begin(), samples.end());
  return samples;
}

struct Options {
  std::size_t messages = 2'000'000;
  std::size_t warmup = 200'000;
  std::uint64_t seed = 42;
  int runs = 5;
};

[[noreturn]] void usage() {
  std::fprintf(stderr,
               "usage: lob_bench [--messages N] [--warmup N] [--seed N] [--runs N]\n");
  std::exit(2);
}

Options parse(int argc, char** argv) {
  Options opt;
  for (int i = 1; i < argc; ++i) {
    const std::string_view flag = argv[i];
    if (i + 1 >= argc) usage();
    const unsigned long long value = std::strtoull(argv[++i], nullptr, 10);
    if (flag == "--messages") {
      opt.messages = static_cast<std::size_t>(value);
    } else if (flag == "--warmup") {
      opt.warmup = static_cast<std::size_t>(value);
    } else if (flag == "--seed") {
      opt.seed = value;
    } else if (flag == "--runs") {
      opt.runs = static_cast<int>(value);
    } else {
      usage();
    }
  }
  if (opt.runs < 1 || opt.messages == 0 || opt.warmup >= opt.messages) usage();
  return opt;
}

}  // namespace

int main(int argc, char** argv) {
  const Options opt = parse(argc, argv);
  using Book = lob::MapBook<CountingListener>;

  lob::WorkloadConfig cfg;
  cfg.seed = opt.seed;
  cfg.messages = opt.messages;
  const std::vector<lob::OrderMsg> msgs = lob::make_workload(cfg);

  std::size_t by_type[5] = {};
  lob::Price lowest = std::numeric_limits<lob::Price>::max();
  lob::Price highest = std::numeric_limits<lob::Price>::min();
  for (const lob::OrderMsg& m : msgs) {
    ++by_type[static_cast<std::size_t>(m.type)];
    if (m.type == lob::MsgType::Limit || m.type == lob::MsgType::Modify) {
      lowest = std::min(lowest, m.price);
      highest = std::max(highest, m.price);
    }
  }

#if defined(NDEBUG) && defined(__OPTIMIZE__)
  const char* build = "optimized";
#else
  const char* build = "NOT OPTIMIZED - do not record these numbers";
#endif

  std::printf("book        map (stage 1 baseline)\n");
  std::printf("build       %s\n", build);
  std::printf("compiler    %s\n", __VERSION__);
  std::printf("workload    seed=%llu messages=%zu warmup=%zu\n",
              static_cast<unsigned long long>(opt.seed), opt.messages, opt.warmup);
  std::printf("mix         limit=%zu market=%zu ioc=%zu cancel=%zu modify=%zu\n",
              by_type[0], by_type[1], by_type[2], by_type[3], by_type[4]);
  std::printf("prices      %lld..%lld ticks (band %lld..%lld)\n",
              static_cast<long long>(lowest), static_cast<long long>(highest),
              static_cast<long long>(cfg.min_price),
              static_cast<long long>(cfg.max_price));

  std::vector<double> rates;
  ThroughputResult last{};
  for (int r = 0; r < opt.runs; ++r) {
    last = run_throughput<Book>(msgs, opt.warmup);
    rates.push_back(last.msgs_per_sec);
  }
  std::sort(rates.begin(), rates.end());

  std::printf("checksum    trades=%llu volume=%llu resting_at_end=%zu\n",
              static_cast<unsigned long long>(last.totals.trades),
              static_cast<unsigned long long>(last.totals.volume),
              last.resting_at_end);
  std::printf("throughput  median=%.0f min=%.0f max=%.0f msgs/s over %d runs\n",
              rates[rates.size() / 2], rates.front(), rates.back(), opt.runs);

  const std::vector<std::uint64_t> lat = run_latency<Book>(msgs, opt.warmup);
  std::printf("timer       steady_clock, ~%llu ns per sample of overhead\n",
              static_cast<unsigned long long>(timer_overhead_ns()));
  std::printf("latency ns  p50=%llu p99=%llu p99.9=%llu max=%llu\n",
              static_cast<unsigned long long>(percentile(lat, 0.50)),
              static_cast<unsigned long long>(percentile(lat, 0.99)),
              static_cast<unsigned long long>(percentile(lat, 0.999)),
              static_cast<unsigned long long>(lat.back()));
  return 0;
}
