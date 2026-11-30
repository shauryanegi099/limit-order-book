# lob

Limit order book + matching engine in C++20. One instrument, price-time
priority, order types: limit, market, IOC, cancel, modify.

Still a work in progress. The plan is to start with the dumbest correct book,
measure it, then replace the slow parts one at a time and keep the numbers for
each step.

| # | step | status |
|---|---|---|
| 1 | naive `std::map` book + tests + baseline bench | done |
| 2 | flat array of price levels, intrusive lists, O(1) id lookup, fuzz vs the map book | |
| 3 | object pool, no malloc on the hot path | |
| 4 | SPSC ring buffer, feed thread -> matching thread | |
| 5 | NASDAQ ITCH 5.0 replay | |
| 6 | proper benchmark harness (rdtsc, pinning), perf | |

## Try it

```bash
cmake --preset release && cmake --build --preset release
./build/release/lob_demo
```

`lob_demo` places a handful of orders and prints the book and the trades after
each step.

## Tests

```bash
ctest --preset release
```

GoogleTest, pulled in with FetchContent. There are unit tests for each rule
(price priority, time priority, modify keeping/losing queue position, ...) and
one randomized test that checks the book is never crossed.

Sanitizers: `asan` preset is ASan + UBSan, `tsan` is ThreadSanitizer. Same
commands, swap the preset name.

Note for macOS: if your Command Line Tools are older than your OS, Apple
clang's ASan can hang on startup (it did for me). Homebrew LLVM works:

```bash
cmake --preset asan -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm@22/bin/clang++ -DCMAKE_C_COMPILER=/opt/homebrew/opt/llvm@22/bin/clang
```

## Benchmark

```bash
./build/release/lob_bench
```

- the workload is generated before the clock starts, from a fixed seed
- own PRNG (splitmix64) so the same seed gives the same messages on mac and linux
- throughput and per-message latency are measured in separate passes
- it prints a `checksum` line (trade count, volume, orders left). Every book
  implementation has to print the same checksum for the same seed, otherwise
  it's not doing the same work and the comparison means nothing

Workload is roughly 48% limit adds, 41% cancels, 8% modifies, 2% IOC,
1% market, with ~10k orders resting.

## Results

Not filled in yet, I only want numbers from the actual benchmark machine in
here.

Hardware: TBD

| step | book | msgs/s | p50 ns | p99 ns | p99.9 ns | vs baseline |
|---|---|---|---|---|---|---|
| 1 | `std::map` | | | | | 1.0x |
| 2 | flat array + intrusive lists | | | | | |
| 3 | + object pool | | | | | |
