// Throughput and latency benchmark on a synthetic order flow.
//
// Flow mix (per operation): 47% limit orders placed 1-50 ticks from a drifting
// mid, 43% cancels of random live orders, 10% market orders. This keeps a
// deep book (~160k resting orders). Two passes over the same flow:
// pass 1 has no timers (throughput), pass 2 times every operation (latency).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "orderbook.hpp"

using namespace ob;
using Clock = std::chrono::steady_clock;

struct Op { std::uint8_t kind; Side side; Price price; Qty qty; OrderId id; };

int main(int argc, char** argv) {
    const std::size_t n_ops = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 5'000'000;
    std::mt19937_64 rng(7);

    // Pre-generate the flow so generation cost is not timed.
    std::vector<Op> ops;
    ops.reserve(n_ops);
    std::vector<OrderId> live;
    live.reserve(n_ops);
    Price mid = 10'000;
    OrderId next = 1;
    for (std::size_t i = 0; i < n_ops; ++i) {
        if (i % 1000 == 0) mid += static_cast<Price>(rng() % 5) - 2;
        const auto r = rng() % 100;
        const Side s = (rng() & 1) ? Side::Buy : Side::Sell;
        if (r < 47 || live.empty()) {
            const Price off = 1 + static_cast<Price>(rng() % 50);
            const Price p = s == Side::Buy ? mid - off : mid + off;
            ops.push_back({0, s, p, static_cast<Qty>(1 + rng() % 500), next});
            live.push_back(next++);
        } else if (r < 90) {
            const std::size_t k = rng() % live.size();
            ops.push_back({1, s, 0, 0, live[k]});
            live[k] = live.back();
            live.pop_back();
        } else {
            ops.push_back({2, s, 0, static_cast<Qty>(1 + rng() % 300), next++});
        }
    }

    auto apply = [](OrderBook& book, const Op& o, std::vector<Trade>& trades) {
        trades.clear();
        if (o.kind == 0) book.add_limit(o.id, o.side, o.price, o.qty, TimeInForce::GTC, trades);
        else if (o.kind == 1) book.cancel(o.id);
        else book.add_market(o.id, o.side, o.qty, trades);
    };
    const std::size_t warm = n_ops / 10;  // builds resting depth before timing
    const std::size_t timed = n_ops - warm;
    std::vector<Trade> trades;
    trades.reserve(4096);

    // Pass 1: throughput, no per-op timers.
    std::uint64_t n_trades = 0;
    std::size_t resting = 0;
    double secs = 0;
    {
        OrderBook book(1, 20'000, 1 << 20);
        for (std::size_t i = 0; i < warm; ++i) apply(book, ops[i], trades);
        const auto t0 = Clock::now();
        for (std::size_t i = warm; i < n_ops; ++i) {
            apply(book, ops[i], trades);
            n_trades += trades.size();
        }
        secs = std::chrono::duration<double>(Clock::now() - t0).count();
        resting = book.live_orders();
    }

    // Pass 2: per-operation latency.
    std::vector<std::uint32_t> lat_ns;
    lat_ns.reserve(timed);
    {
        OrderBook book(1, 20'000, 1 << 20);
        for (std::size_t i = 0; i < warm; ++i) apply(book, ops[i], trades);
        for (std::size_t i = warm; i < n_ops; ++i) {
            const auto a = Clock::now();
            apply(book, ops[i], trades);
            const auto b = Clock::now();
            lat_ns.push_back(static_cast<std::uint32_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()));
        }
    }

    std::sort(lat_ns.begin(), lat_ns.end());
    auto pct = [&](double p) { return lat_ns[static_cast<std::size_t>(p * (lat_ns.size() - 1))]; };

    std::printf("timed ops        : %zu (after %zu warm-up)\n", timed, warm);
    std::printf("trades generated : %llu\n", static_cast<unsigned long long>(n_trades));
    std::printf("resting orders   : %zu at end\n", resting);
    std::printf("throughput       : %.2f M ops/sec\n", timed / secs / 1e6);
    std::printf("latency ns (timer resolution ~42ns on Apple Silicon)\n                   : p50 %u  p90 %u  p99 %u  p99.9 %u  max %u\n",
                pct(0.50), pct(0.90), pct(0.99), pct(0.999), lat_ns.back());
    return 0;
}
