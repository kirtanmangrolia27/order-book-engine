# Limit Order Book Matching Engine (C++20)

A single-instrument exchange matching engine with price-time (FIFO) priority,
the core data structure behind every electronic exchange and market-making
system. No dependencies, no allocation on the hot path, verified against a
reference model on 200,000 random operations.

![ci](https://github.com/kirtanmangrolia27/order-book-engine/actions/workflows/ci.yml/badge.svg)

## Results

Apple M5 Pro, clang 21, `-O3`, 5M-operation synthetic flow (47% limit, 43% cancel,
10% market), book holding ~160k resting orders:

| Metric | Result |
|---|---|
| Throughput | ~30M operations/sec (single thread) |
| Latency p50 / p99 / p99.9 | ≤42 ns / ≤210 ns / ≤340 ns |
| Correctness | 46 checks + 200k-op differential test, clean under AddressSanitizer + UBSan |

Latency is measured per operation with `std::chrono::steady_clock`, whose
resolution on Apple Silicon is ~42 ns, so the p50 is at the timer floor.
Numbers vary run to run by about ±10%; run `make bench` to reproduce.

## Features

- **Order types:** limit (GTC), immediate-or-cancel (IOC), fill-or-kill (FOK), market
- **Cancel and modify:** a quantity decrease keeps queue position; a price change or
  quantity increase loses it and can trade, matching real exchange rules
- **Market data:** best bid/ask, depth and order count per level, top-N levels
- **Validation:** price band, zero quantity and duplicate order id rejects

## Design

| Choice | Why |
|---|---|
| Prices as integer ticks in a fixed band, one flat array of levels per side | O(1) level lookup, no tree rebalancing, cache-friendly |
| Orders in a preallocated pool, linked into their level by `prev`/`next` indices | O(1) add, cancel and fill with no heap allocation; indices instead of pointers keep the pool relocatable |
| Order id → pool slot in a hash map | O(1) cancel / modify by id |
| Best bid/ask cached, rescanned only when the best level empties | Matching starts at the top of book without searching |
| Trades appended to a caller-owned buffer | No callbacks or virtual dispatch in the matching loop |
| FOK checks available liquidity before touching the book | All-or-nothing without rollback |

## Testing

`tests/test_orderbook.cpp` covers price-time priority, partial fills, IOC/FOK/market
behavior, priority rules on modify, best-price updates on cancel and rejects. A
differential test replays 200,000 random adds and cancels through the engine and
through a deliberately simple reference book (`std::map` + `std::deque`) and
requires identical trades, best prices and order counts after every step.
CI runs everything with GCC and Clang, including under AddressSanitizer and
UndefinedBehaviorSanitizer.

## Build

```bash
make test       # unit + differential tests
make sanitize   # same tests under ASan + UBSan
make bench      # throughput and latency (optional arg: number of ops)
```

## Layout

```
include/orderbook.hpp   public API
src/orderbook.cpp       matching engine
tests/                  unit + differential tests
bench/                  synthetic-flow benchmark
```

## Possible extensions

Multiple instruments with a symbol router, an ITCH/FIX-style message parser,
self-trade prevention, and lock-free SPSC queues between a network thread
and the matching thread.

## Docker

```bash
docker build -t order-book-engine .   # compiles and runs the test suite on Linux (gcc 14)
docker run --rm order-book-engine 1000000
```

CI builds this image and runs the benchmark in it on every push, alongside the g++/clang++ test matrix.
