#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>

#include "lob/types.hpp"

namespace lob {

// The slow book. std::map per side, std::list per price level, unordered_map
// for id lookup. Textbook version basically.
//
// It's slow on purpose-ish: this is the reference the fast book gets fuzzed
// against and the baseline number for the README, so I want it boring and
// obviously right. It mallocs for every list node / hash node / map node and
// walks a red-black tree to find a level. That's the stuff the later versions
// get rid of.
//
// TODO: no self-trade prevention, an account can trade with itself
template <TradeListener Listener>
class MapBook {
  struct Order {
    OrderId id;
    Qty qty;
  };

  struct Level {
    std::uint64_t total = 0;  // sum of qty in orders, kept in sync by hand
    std::list<Order> orders;  // front = oldest = trades first
  };

  // where a resting order lives so cancel doesn't have to go looking for it.
  // list iterators stay valid when other elements get erased, that's the
  // whole reason this is a list
  struct Locator {
    Side side;
    Price price;
    typename std::list<Order>::iterator pos;
  };

  Listener& listener_;
  std::map<Price, Level, std::greater<>> bids_;  // highest price first
  std::map<Price, Level> asks_;                  // lowest price first
  std::unordered_map<OrderId, Locator> index_;

 public:
  explicit MapBook(Listener& l) noexcept : listener_(l) {}

  // match first, whatever is left rests at `price`
  Status add_limit(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0) return Status::InvalidQty;
    if (index_.contains(id)) return Status::DuplicateId;

    Qty left = match(id, side, price, qty);
    if (left == 0) return Status::Ok;

    if (side == Side::Buy) {
      Level& lvl = bids_[price];
      lvl.orders.push_back({id, left});
      lvl.total += left;
      index_[id] = Locator{side, price, std::prev(lvl.orders.end())};
    } else {
      Level& lvl = asks_[price];
      lvl.orders.push_back({id, left});
      lvl.total += left;
      index_[id] = Locator{side, price, std::prev(lvl.orders.end())};
    }
    return Status::Ok;
  }

  // like a limit but the leftover is thrown away
  Status add_ioc(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0) return Status::InvalidQty;
    if (index_.contains(id)) return Status::DuplicateId;
    match(id, side, price, qty);
    return Status::Ok;
  }

  // market = IOC with no price limit, so just use the biggest/smallest price.
  // (won't work once prices index into an array, fix in stage 2)
  Status add_market(OrderId id, Side side, Qty qty) {
    Price p = std::numeric_limits<Price>::max();
    if (side == Side::Sell) p = std::numeric_limits<Price>::min();
    return add_ioc(id, side, p, qty);
  }

  Status cancel(OrderId id) {
    auto it = index_.find(id);
    if (it == index_.end()) return Status::UnknownId;

    Locator loc = it->second;
    // the find() here is O(log n). could keep the map iterator in the Locator
    // but bids/asks are different types and this is the slow book anyway
    if (loc.side == Side::Buy) {
      auto lvl = bids_.find(loc.price);
      lvl->second.total -= loc.pos->qty;
      lvl->second.orders.erase(loc.pos);
      if (lvl->second.orders.empty()) bids_.erase(lvl);
    } else {
      auto lvl = asks_.find(loc.price);
      lvl->second.total -= loc.pos->qty;
      lvl->second.orders.erase(loc.pos);
      if (lvl->second.orders.empty()) asks_.erase(lvl);
    }
    index_.erase(it);
    return Status::Ok;
  }

  // new_qty is the new OPEN quantity, not a delta
  Status modify(OrderId id, Price new_price, Qty new_qty) {
    if (new_qty == 0) return Status::InvalidQty;
    auto it = index_.find(id);
    if (it == index_.end()) return Status::UnknownId;

    Locator loc = it->second;
    Qty old_qty = loc.pos->qty;

    if (new_price == loc.price && new_qty <= old_qty) {
      // qty down at the same price: stays where it is in the queue
      Qty diff = old_qty - new_qty;
      if (loc.side == Side::Buy)
        bids_.find(loc.price)->second.total -= diff;
      else
        asks_.find(loc.price)->second.total -= diff;
      loc.pos->qty = new_qty;
      return Status::Ok;
    }

    // price changed or qty went up -> cancel + new order. goes to the back
    // and can trade right away if the new price crosses
    cancel(id);
    return add_limit(id, loc.side, new_price, new_qty);
  }


  // ---- read only stuff (tests, workload generator) ----

  std::optional<Price> best_bid() const {
    if (bids_.empty()) return std::nullopt;
    return bids_.begin()->first;
  }
  std::optional<Price> best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return asks_.begin()->first;
  }

  std::uint64_t volume_at(Side side, Price price) const {
    if (side == Side::Buy) {
      auto it = bids_.find(price);
      return it == bids_.end() ? 0 : it->second.total;
    }
    auto it = asks_.find(price);
    return it == asks_.end() ? 0 : it->second.total;
  }

  // 0 if it isn't resting (filled, cancelled, never existed)
  Qty open_qty(OrderId id) const {
    auto it = index_.find(id);
    if (it == index_.end()) return 0;
    return it->second.pos->qty;
  }

  std::size_t order_count() const { return index_.size(); }
  std::size_t level_count(Side side) const {
    return side == Side::Buy ? bids_.size() : asks_.size();
  }

 private:
  // best level first, oldest order first, until the taker is filled or the
  // next level doesn't cross. returns what's left of the taker
  Qty match(OrderId taker, Side side, Price limit, Qty qty) {
    if (side == Side::Buy) {
      while (qty > 0 && !asks_.empty()) {
        auto best = asks_.begin();
        if (best->first > limit) break;  // cheapest seller wants too much

        Level& lvl = best->second;
        while (qty > 0 && !lvl.orders.empty()) {
          Order& o = lvl.orders.front();
          Qty fill = std::min(qty, o.qty);
          o.qty -= fill;
          lvl.total -= fill;
          qty -= fill;
          listener_.on_trade(Trade{o.id, taker, best->first, fill, side});
          if (o.qty == 0) {
            index_.erase(o.id);
            lvl.orders.pop_front();
          }
        }
        // don't leave an empty level behind or best_ask() would lie
        if (lvl.orders.empty()) asks_.erase(best);
      }
    } else {
      // same loop against the bids.
      // TODO this is copy paste of the above, merge them at some point
      while (qty > 0 && !bids_.empty()) {
        auto best = bids_.begin();
        if (best->first < limit) break;

        Level& lvl = best->second;
        while (qty > 0 && !lvl.orders.empty()) {
          Order& o = lvl.orders.front();
          Qty fill = std::min(qty, o.qty);
          o.qty -= fill;
          lvl.total -= fill;
          qty -= fill;
          listener_.on_trade(Trade{o.id, taker, best->first, fill, side});
          if (o.qty == 0) {
            index_.erase(o.id);
            lvl.orders.pop_front();
          }
        }
        if (lvl.orders.empty()) bids_.erase(best);
      }
    }
    return qty;
  }
};

}  // namespace lob
