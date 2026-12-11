// Limit order book matching engine.
//
// Price-time priority (FIFO) matching for a single instrument.
// Prices are integer ticks inside a fixed band, so every price level lives in a
// flat array and lookups are O(1). Orders live in a preallocated pool and are
// linked into their level with intrusive prev/next indices, so add, cancel and
// fill never allocate on the hot path.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ob {

using OrderId = std::uint64_t;
using Price = std::int64_t;   // in ticks
using Qty = std::uint32_t;

enum class Side : std::uint8_t { Buy, Sell };

enum class TimeInForce : std::uint8_t {
    GTC,  // rest any unfilled remainder on the book
    IOC,  // fill what is possible now, cancel the rest
    FOK,  // fill the whole quantity now or do nothing
};

enum class Status : std::uint8_t {
    Accepted,          // fully or partly rested / filled as requested
    Filled,            // fully filled on entry
    Cancelled,         // IOC remainder cancelled, or FOK killed
    RejectedPrice,     // price outside the configured band
    RejectedQty,       // zero quantity
    RejectedDuplicate, // order id already live
    UnknownOrder,      // cancel / modify of an id that is not live
};

struct Trade {
    OrderId maker;
    OrderId taker;
    Price price;
    Qty qty;
    Side taker_side;
};

struct Level {
    std::uint32_t head = kNil;
    std::uint32_t tail = kNil;
    std::uint64_t total_qty = 0;
    std::uint32_t count = 0;
    static constexpr std::uint32_t kNil = 0xFFFFFFFFu;
};

class OrderBook {
public:
    // Prices must fall in [min_price, max_price]. capacity = max resting orders.
    OrderBook(Price min_price, Price max_price, std::size_t capacity);

    // Limit order. Trades are appended to `trades`.
    Status add_limit(OrderId id, Side side, Price price, Qty qty,
                     TimeInForce tif, std::vector<Trade>& trades);

    // Market order: sweeps the opposite side, never rests.
    Status add_market(OrderId id, Side side, Qty qty, std::vector<Trade>& trades);

    Status cancel(OrderId id);

    // Change price and/or quantity. A pure quantity decrease keeps time
    // priority; any price change or quantity increase re-queues the order
    // (and may trade, exactly like a new order).
    Status modify(OrderId id, Price new_price, Qty new_qty, std::vector<Trade>& trades);

    // Market data
    bool has_bid() const { return best_bid_ >= min_price_; }
    bool has_ask() const { return best_ask_ <= max_price_; }
    Price best_bid() const { return best_bid_; }
    Price best_ask() const { return best_ask_; }
    std::uint64_t depth_at(Side side, Price price) const;
    std::uint32_t orders_at(Side side, Price price) const;
    std::size_t live_orders() const { return index_.size(); }
    // Remaining quantity of a live order, 0 if not live.
    Qty remaining(OrderId id) const;

    // Top `n` levels as (price, total qty), best first.
    std::vector<std::pair<Price, std::uint64_t>> top_levels(Side side, std::size_t n) const;

private:
    struct Order {
        OrderId id;
        Price price;
        Qty qty;
        Side side;
        std::uint32_t prev;
        std::uint32_t next;
    };

    Level& level(Side s, Price p) {
        return (s == Side::Buy ? bids_ : asks_)[static_cast<std::size_t>(p - min_price_)];
    }
    const Level& level(Side s, Price p) const {
        return (s == Side::Buy ? bids_ : asks_)[static_cast<std::size_t>(p - min_price_)];
    }
    bool in_band(Price p) const { return p >= min_price_ && p <= max_price_; }

    Qty match(OrderId taker, Side side, Price limit, Qty qty, std::vector<Trade>& trades);
    std::uint64_t available(Side taker_side, Price limit, std::uint64_t need) const;
    void rest(OrderId id, Side side, Price price, Qty qty);
    void unlink(std::uint32_t idx);
    void refresh_best_after_empty(Side side, Price emptied);
    std::uint32_t alloc();
    void release(std::uint32_t idx);

    Price min_price_;
    Price max_price_;
    Price best_bid_;   // min_price_ - 1 when empty
    Price best_ask_;   // max_price_ + 1 when empty
    std::vector<Level> bids_;
    std::vector<Level> asks_;
    std::vector<Order> pool_;
    std::vector<std::uint32_t> free_;
    std::unordered_map<OrderId, std::uint32_t> index_;
};

}  // namespace ob
