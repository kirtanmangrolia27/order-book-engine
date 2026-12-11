#include "orderbook.hpp"

#include <algorithm>
#include <stdexcept>

namespace ob {

namespace {
constexpr std::uint32_t kNil = Level::kNil;
inline Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }
// Does a resting price `p` cross a taker with limit `limit`?
inline bool crosses(Side taker, Price limit, Price p) {
    return taker == Side::Buy ? p <= limit : p >= limit;
}
}  // namespace

OrderBook::OrderBook(Price min_price, Price max_price, std::size_t capacity)
    : min_price_(min_price),
      max_price_(max_price),
      best_bid_(min_price - 1),
      best_ask_(max_price + 1) {
    if (max_price < min_price) throw std::invalid_argument("empty price band");
    const auto n = static_cast<std::size_t>(max_price - min_price + 1);
    bids_.resize(n);
    asks_.resize(n);
    pool_.resize(capacity);
    free_.reserve(capacity);
    for (std::size_t i = capacity; i-- > 0;) free_.push_back(static_cast<std::uint32_t>(i));
    index_.reserve(capacity * 2);
}

std::uint32_t OrderBook::alloc() {
    if (free_.empty()) {  // grow the pool; rare, never on a warmed-up book
        const auto old = pool_.size();
        const auto grow = std::max<std::size_t>(old, 1024);
        pool_.resize(old + grow);
        for (std::size_t i = old + grow; i-- > old;) free_.push_back(static_cast<std::uint32_t>(i));
    }
    const auto idx = free_.back();
    free_.pop_back();
    return idx;
}

void OrderBook::release(std::uint32_t idx) { free_.push_back(idx); }

Status OrderBook::add_limit(OrderId id, Side side, Price price, Qty qty,
                            TimeInForce tif, std::vector<Trade>& trades) {
    if (qty == 0) return Status::RejectedQty;
    if (!in_band(price)) return Status::RejectedPrice;
    if (index_.count(id)) return Status::RejectedDuplicate;

    if (tif == TimeInForce::FOK && available(side, price, qty) < qty) return Status::Cancelled;

    const Qty left = match(id, side, price, qty, trades);
    if (left == 0) return Status::Filled;
    if (tif != TimeInForce::GTC) return Status::Cancelled;  // IOC remainder
    rest(id, side, price, left);
    return Status::Accepted;
}

Status OrderBook::add_market(OrderId id, Side side, Qty qty, std::vector<Trade>& trades) {
    if (qty == 0) return Status::RejectedQty;
    if (index_.count(id)) return Status::RejectedDuplicate;
    const Price limit = side == Side::Buy ? max_price_ : min_price_;
    const Qty left = match(id, side, limit, qty, trades);
    return left == 0 ? Status::Filled : Status::Cancelled;
}

std::uint64_t OrderBook::available(Side taker, Price limit, std::uint64_t need) const {
    std::uint64_t got = 0;
    if (taker == Side::Buy) {
        for (Price p = best_ask_; p <= std::min(limit, max_price_) && got < need; ++p)
            got += level(Side::Sell, p).total_qty;
    } else {
        for (Price p = best_bid_; p >= std::max(limit, min_price_) && got < need; --p)
            got += level(Side::Buy, p).total_qty;
    }
    return got;
}

Qty OrderBook::match(OrderId taker, Side side, Price limit, Qty qty, std::vector<Trade>& trades) {
    const Side maker_side = opposite(side);
    while (qty > 0) {
        const Price best = side == Side::Buy ? best_ask_ : best_bid_;
        const bool book_empty = side == Side::Buy ? !has_ask() : !has_bid();
        if (book_empty || !crosses(side, limit, best)) break;

        Level& lv = level(maker_side, best);
        while (qty > 0 && lv.head != kNil) {
            const std::uint32_t mi = lv.head;
            Order& m = pool_[mi];
            const Qty fill = std::min(qty, m.qty);
            trades.push_back(Trade{m.id, taker, best, fill, side});
            qty -= fill;
            m.qty -= fill;
            lv.total_qty -= fill;
            if (m.qty == 0) {
                index_.erase(m.id);
                unlink(mi);
                release(mi);
            }
        }
        if (lv.head == kNil) refresh_best_after_empty(maker_side, best);
    }
    return qty;
}

void OrderBook::rest(OrderId id, Side side, Price price, Qty qty) {
    const std::uint32_t idx = alloc();
    Level& lv = level(side, price);
    pool_[idx] = Order{id, price, qty, side, lv.tail, kNil};
    if (lv.tail != kNil) pool_[lv.tail].next = idx; else lv.head = idx;
    lv.tail = idx;
    lv.total_qty += qty;
    ++lv.count;
    index_.emplace(id, idx);
    if (side == Side::Buy) best_bid_ = std::max(best_bid_, price);
    else best_ask_ = std::min(best_ask_, price);
}

void OrderBook::unlink(std::uint32_t idx) {
    Order& o = pool_[idx];
    Level& lv = level(o.side, o.price);
    if (o.prev != kNil) pool_[o.prev].next = o.next; else lv.head = o.next;
    if (o.next != kNil) pool_[o.next].prev = o.prev; else lv.tail = o.prev;
    --lv.count;
}

void OrderBook::refresh_best_after_empty(Side side, Price emptied) {
    if (side == Side::Buy) {
        if (emptied != best_bid_) return;
        Price p = emptied - 1;
        while (p >= min_price_ && level(Side::Buy, p).head == kNil) --p;
        best_bid_ = p;  // min_price_-1 if empty
    } else {
        if (emptied != best_ask_) return;
        Price p = emptied + 1;
        while (p <= max_price_ && level(Side::Sell, p).head == kNil) ++p;
        best_ask_ = p;  // max_price_+1 if empty
    }
}

Status OrderBook::cancel(OrderId id) {
    const auto it = index_.find(id);
    if (it == index_.end()) return Status::UnknownOrder;
    const std::uint32_t idx = it->second;
    const Order o = pool_[idx];
    index_.erase(it);
    level(o.side, o.price).total_qty -= o.qty;
    unlink(idx);
    release(idx);
    if (level(o.side, o.price).head == kNil) refresh_best_after_empty(o.side, o.price);
    return Status::Accepted;
}

Status OrderBook::modify(OrderId id, Price new_price, Qty new_qty, std::vector<Trade>& trades) {
    const auto it = index_.find(id);
    if (it == index_.end()) return Status::UnknownOrder;
    if (new_qty == 0) return cancel(id);
    if (!in_band(new_price)) return Status::RejectedPrice;
    Order& o = pool_[it->second];
    if (new_price == o.price && new_qty <= o.qty) {  // keeps queue position
        level(o.side, o.price).total_qty -= (o.qty - new_qty);
        o.qty = new_qty;
        return Status::Accepted;
    }
    const Side side = o.side;
    cancel(id);
    return add_limit(id, side, new_price, new_qty, TimeInForce::GTC, trades);
}

std::uint64_t OrderBook::depth_at(Side side, Price price) const {
    return in_band(price) ? level(side, price).total_qty : 0;
}

std::uint32_t OrderBook::orders_at(Side side, Price price) const {
    return in_band(price) ? level(side, price).count : 0;
}

Qty OrderBook::remaining(OrderId id) const {
    const auto it = index_.find(id);
    return it == index_.end() ? 0 : pool_[it->second].qty;
}

std::vector<std::pair<Price, std::uint64_t>> OrderBook::top_levels(Side side, std::size_t n) const {
    std::vector<std::pair<Price, std::uint64_t>> out;
    if (side == Side::Buy) {
        for (Price p = best_bid_; p >= min_price_ && out.size() < n; --p)
            if (const auto q = level(side, p).total_qty) out.emplace_back(p, q);
    } else {
        for (Price p = best_ask_; p <= max_price_ && out.size() < n; ++p)
            if (const auto q = level(side, p).total_qty) out.emplace_back(p, q);
    }
    return out;
}

}  // namespace ob
