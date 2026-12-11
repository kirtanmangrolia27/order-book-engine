// Unit tests plus a randomized differential test against a simple reference
// book (std::map + std::deque). No external test framework needed.
#include <cstdio>
#include <deque>
#include <map>
#include <random>
#include <string>

#include "orderbook.hpp"

using namespace ob;

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_fail;                                                            \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                        \
    } while (0)

static void test_rest_and_best() {
    OrderBook b(1, 1000, 16);
    std::vector<Trade> t;
    CHECK(b.add_limit(1, Side::Buy, 100, 10, TimeInForce::GTC, t) == Status::Accepted);
    CHECK(b.add_limit(2, Side::Buy, 101, 5, TimeInForce::GTC, t) == Status::Accepted);
    CHECK(b.add_limit(3, Side::Sell, 105, 7, TimeInForce::GTC, t) == Status::Accepted);
    CHECK(t.empty());
    CHECK(b.best_bid() == 101);
    CHECK(b.best_ask() == 105);
    CHECK(b.depth_at(Side::Buy, 100) == 10);
    CHECK(b.live_orders() == 3);
}

static void test_price_time_priority() {
    OrderBook b(1, 1000, 16);
    std::vector<Trade> t;
    b.add_limit(1, Side::Sell, 100, 5, TimeInForce::GTC, t);
    b.add_limit(2, Side::Sell, 100, 5, TimeInForce::GTC, t);
    b.add_limit(3, Side::Sell, 99, 5, TimeInForce::GTC, t);
    CHECK(b.add_limit(10, Side::Buy, 100, 12, TimeInForce::GTC, t) == Status::Filled);
    CHECK(t.size() == 3);
    CHECK(t[0].maker == 3 && t[0].price == 99 && t[0].qty == 5);  // better price first
    CHECK(t[1].maker == 1 && t[1].qty == 5);                      // then FIFO
    CHECK(t[2].maker == 2 && t[2].qty == 2);
    CHECK(b.remaining(2) == 3);
    CHECK(b.best_ask() == 100);
}

static void test_partial_fill_rests_remainder() {
    OrderBook b(1, 1000, 16);
    std::vector<Trade> t;
    b.add_limit(1, Side::Sell, 100, 4, TimeInForce::GTC, t);
    CHECK(b.add_limit(2, Side::Buy, 101, 10, TimeInForce::GTC, t) == Status::Accepted);
    CHECK(t.size() == 1 && t[0].price == 100);  // trades at the maker's price
    CHECK(!b.has_ask());
    CHECK(b.best_bid() == 101 && b.remaining(2) == 6);
}

static void test_ioc_fok_market() {
    OrderBook b(1, 1000, 16);
    std::vector<Trade> t;
    b.add_limit(1, Side::Sell, 100, 5, TimeInForce::GTC, t);
    b.add_limit(2, Side::Sell, 102, 5, TimeInForce::GTC, t);

    CHECK(b.add_limit(3, Side::Buy, 101, 8, TimeInForce::IOC, t) == Status::Cancelled);
    CHECK(t.size() == 1 && t[0].qty == 5);
    CHECK(b.remaining(3) == 0 && !b.has_bid());  // IOC never rests

    t.clear();
    CHECK(b.add_limit(4, Side::Buy, 102, 6, TimeInForce::FOK, t) == Status::Cancelled);
    CHECK(t.empty() && b.remaining(2) == 5);  // FOK all-or-nothing
    CHECK(b.add_limit(5, Side::Buy, 102, 5, TimeInForce::FOK, t) == Status::Filled);
    CHECK(t.size() == 1);

    b.add_limit(6, Side::Buy, 50, 3, TimeInForce::GTC, t);
    t.clear();
    CHECK(b.add_market(7, Side::Sell, 10, t) == Status::Cancelled);  // only 3 available
    CHECK(t.size() == 1 && t[0].qty == 3 && !b.has_bid());
}

static void test_cancel_and_modify() {
    OrderBook b(1, 1000, 16);
    std::vector<Trade> t;
    b.add_limit(1, Side::Buy, 100, 5, TimeInForce::GTC, t);
    b.add_limit(2, Side::Buy, 100, 5, TimeInForce::GTC, t);
    b.add_limit(3, Side::Buy, 98, 5, TimeInForce::GTC, t);
    CHECK(b.cancel(99) == Status::UnknownOrder);
    CHECK(b.add_limit(2, Side::Buy, 97, 1, TimeInForce::GTC, t) == Status::RejectedDuplicate);

    // Quantity decrease keeps priority: order 1 still trades first.
    CHECK(b.modify(1, 100, 2, t) == Status::Accepted);
    CHECK(b.depth_at(Side::Buy, 100) == 7);
    b.add_limit(10, Side::Sell, 100, 3, TimeInForce::GTC, t);
    CHECK(t.size() == 2 && t[0].maker == 1 && t[1].maker == 2);

    // Quantity increase loses priority.
    t.clear();
    b.add_limit(4, Side::Buy, 98, 5, TimeInForce::GTC, t);
    CHECK(b.modify(3, 98, 9, t) == Status::Accepted);
    CHECK(b.cancel(2) == Status::Accepted);
    b.add_limit(11, Side::Sell, 98, 1, TimeInForce::GTC, t);
    CHECK(t.size() == 1 && t[0].maker == 4);

    // Cancelling the last order at the best level moves the best price.
    t.clear();
    CHECK(b.best_bid() == 98);
    CHECK(b.cancel(4) == Status::Accepted && b.cancel(3) == Status::Accepted);
    CHECK(!b.has_bid());

    // Repricing through the spread trades like a new order.
    b.add_limit(20, Side::Sell, 110, 5, TimeInForce::GTC, t);
    b.add_limit(21, Side::Buy, 105, 5, TimeInForce::GTC, t);
    CHECK(b.modify(21, 110, 5, t) == Status::Filled);
    CHECK(t.size() == 1 && t[0].maker == 20 && t[0].taker == 21);
}

static void test_rejects() {
    OrderBook b(100, 200, 4);
    std::vector<Trade> t;
    CHECK(b.add_limit(1, Side::Buy, 99, 1, TimeInForce::GTC, t) == Status::RejectedPrice);
    CHECK(b.add_limit(1, Side::Buy, 201, 1, TimeInForce::GTC, t) == Status::RejectedPrice);
    CHECK(b.add_limit(1, Side::Buy, 150, 0, TimeInForce::GTC, t) == Status::RejectedQty);
    // Pool grows past initial capacity without losing orders.
    for (OrderId i = 1; i <= 50; ++i) b.add_limit(i, Side::Buy, 150, 1, TimeInForce::GTC, t);
    CHECK(b.live_orders() == 50 && b.depth_at(Side::Buy, 150) == 50);
}

// ---------------- reference model ----------------
struct RefBook {
    struct O { OrderId id; Qty q; };
    std::map<Price, std::deque<O>, std::greater<Price>> bids;
    std::map<Price, std::deque<O>> asks;
    std::map<OrderId, std::pair<Side, Price>> where;

    template <class M>
    void sweep(M& book, OrderId taker, Side side, Price lim, Qty& q, std::vector<Trade>& t) {
        while (q && !book.empty()) {
            auto it = book.begin();
            if (side == Side::Buy ? it->first > lim : it->first < lim) break;
            auto& dq = it->second;
            while (q && !dq.empty()) {
                auto& m = dq.front();
                const Qty f = std::min(q, m.q);
                t.push_back({m.id, taker, it->first, f, side});
                q -= f; m.q -= f;
                if (!m.q) { where.erase(m.id); dq.pop_front(); }
            }
            if (dq.empty()) book.erase(it);
        }
    }
    void add(OrderId id, Side s, Price p, Qty q, std::vector<Trade>& t) {
        if (s == Side::Buy) sweep(asks, id, s, p, q, t); else sweep(bids, id, s, p, q, t);
        if (!q) return;
        if (s == Side::Buy) bids[p].push_back({id, q}); else asks[p].push_back({id, q});
        where[id] = {s, p};
    }
    void cancel(OrderId id) {
        auto w = where.find(id);
        if (w == where.end()) return;
        auto erase_from = [&](auto& book) {
            auto& dq = book[w->second.second];
            for (auto i = dq.begin(); i != dq.end(); ++i) if (i->id == id) { dq.erase(i); break; }
            if (dq.empty()) book.erase(w->second.second);
        };
        if (w->second.first == Side::Buy) erase_from(bids); else erase_from(asks);
        where.erase(w);
    }
};

static void test_differential_random() {
    std::mt19937_64 rng(42);
    OrderBook b(900, 1100, 1024);
    RefBook r;
    std::vector<Trade> t1, t2;
    std::vector<OrderId> live;
    OrderId next = 1;
    int mismatches = 0;
    for (int step = 0; step < 200000; ++step) {
        t1.clear(); t2.clear();
        const int op = static_cast<int>(rng() % 10);
        if (op < 7 || live.empty()) {
            const Side s = (rng() & 1) ? Side::Buy : Side::Sell;
            const Price p = 1000 + static_cast<Price>(rng() % 41) - 20;
            const Qty q = 1 + static_cast<Qty>(rng() % 100);
            const OrderId id = next++;
            b.add_limit(id, s, p, q, TimeInForce::GTC, t1);
            r.add(id, s, p, q, t2);
            if (b.remaining(id)) live.push_back(id);
        } else {
            const std::size_t k = rng() % live.size();
            const OrderId id = live[k];
            live[k] = live.back(); live.pop_back();
            b.cancel(id);
            r.cancel(id);
        }
        bool same = t1.size() == t2.size();
        for (std::size_t i = 0; same && i < t1.size(); ++i)
            same = t1[i].maker == t2[i].maker && t1[i].price == t2[i].price && t1[i].qty == t2[i].qty;
        same = same && b.has_bid() == !r.bids.empty() && b.has_ask() == !r.asks.empty();
        if (same && b.has_bid()) same = b.best_bid() == r.bids.begin()->first;
        if (same && b.has_ask()) same = b.best_ask() == r.asks.begin()->first;
        same = same && b.live_orders() == r.where.size();
        if (!same) ++mismatches;
    }
    CHECK(mismatches == 0);
}

int main() {
    struct { const char* name; void (*fn)(); } tests[] = {
        {"rest_and_best", test_rest_and_best},
        {"price_time_priority", test_price_time_priority},
        {"partial_fill_rests_remainder", test_partial_fill_rests_remainder},
        {"ioc_fok_market", test_ioc_fok_market},
        {"cancel_and_modify", test_cancel_and_modify},
        {"rejects", test_rejects},
        {"differential_random_200k_ops", test_differential_random},
    };
    for (auto& tc : tests) {
        const int before = g_fail;
        tc.fn();
        std::printf("%s %s\n", g_fail == before ? "[pass]" : "[FAIL]", tc.name);
    }
    std::printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
