#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "lob/apply.hpp"
#include "lob/map_book.hpp"
#include "lob/types.hpp"

namespace lob {

// splitmix64. Rolling my own instead of <random> because
// std::uniform_int_distribution isn't guaranteed to give the same numbers on
// libc++ and libstdc++, so seed 42 on my mac != seed 42 on linux.
class SplitMix64 {
 public:
  explicit constexpr SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}

  constexpr std::uint64_t next() noexcept {
    std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
  }

  // [0, n). yes there's modulo bias, doesn't matter for this
  constexpr std::uint64_t below(std::uint64_t n) noexcept { return next() % n; }

 private:
  std::uint64_t state_;
};

struct WorkloadConfig {
  std::uint64_t seed = 42;
  std::size_t messages = 1'000'000;
  // more adds below this many resting orders, more cancels above it, so the
  // book sits around this size instead of growing forever or emptying out
  std::size_t target_resting = 10'000;
  Price start_price = 10'000;
  Price min_price = 9'000;  // nothing is ever generated outside [min, max]
  Price max_price = 11'000;
  Price depth = 20;  // how far behind the best price passive orders can land
  Qty max_qty = 500;
};

// Fake order flow, same output for the same seed.
//
// Runs a MapBook on the side ("shadow") while generating. Needed for 2 things:
//  - cancels/modifies should hit orders that are actually still alive
//  - new orders get priced off the real best bid/ask
// First version priced everything around a made up random-walk mid and about
// a third of the messages ended up trading, which looks nothing like a real
// feed. Now it's mostly adds + cancels with a few % that trade.
inline std::vector<OrderMsg> make_workload(const WorkloadConfig& cfg) {
  struct NullListener {
    void on_trade(const Trade&) noexcept {}
  };
  struct Live {
    OrderId id;
    Side side;
    Price price;
  };

  NullListener null_listener;
  MapBook<NullListener> shadow(null_listener);
  std::vector<Live> live;  // can contain dead orders, cleaned up in pick_live
  std::vector<OrderMsg> out;
  out.reserve(cfg.messages);

  SplitMix64 rng(cfg.seed);
  OrderId next_id = 1;
  const auto pick_live = [&]() -> Live* {
    while (!live.empty()) {
      const std::size_t i = static_cast<std::size_t>(rng.below(live.size()));
      if (shadow.open_qty(live[i].id) > 0) return &live[i];
      live[i] = live.back();
      live.pop_back();
    }
    return nullptr;
  };
  const auto random_qty = [&] {
    return static_cast<Qty>(1 + rng.below(cfg.max_qty));
  };
  const auto random_side = [&] {
    return rng.below(2) == 0 ? Side::Buy : Side::Sell;
  };
  const auto offset = [&](Price n) {
    return static_cast<Price>(rng.below(static_cast<std::uint64_t>(n)));
  };
  const auto in_band = [&](Price p) {
    return std::clamp(p, cfg.min_price, cfg.max_price);
  };
  // best price on that side. if the side is empty fake one next to the other
  // side (or the start price when the whole book is empty)
  const auto touch = [&](Side side) -> Price {
    const auto bid = shadow.best_bid();
    const auto ask = shadow.best_ask();
    if (side == Side::Buy) {
      return bid ? *bid : (ask ? *ask - 1 : cfg.start_price - 1);
    }
    return ask ? *ask : (bid ? *bid + 1 : cfg.start_price + 1);
  };
  // crosses the spread -> trades right away
  const auto aggressive_price = [&](Side side) {
    return in_band(side == Side::Buy ? touch(Side::Sell) + offset(2)
                                     : touch(Side::Buy) - offset(2));
  };
  // at or behind the best price on its own side. 1 in 8 improves by a tick
  // if the spread is wide enough
  const auto passive_price = [&](Side side) {
    const Price own = touch(side);
    const bool room = touch(Side::Sell) - touch(Side::Buy) > 1;
    if (room && rng.below(8) == 0) {
      return in_band(side == Side::Buy ? own + 1 : own - 1);
    }
    const Price away = offset(cfg.depth);
    return in_band(side == Side::Buy ? own - away : own + away);
  };

  while (out.size() < cfg.messages) {
    const bool thin = shadow.order_count() < cfg.target_resting;
    const std::uint64_t cancel_pct = thin ? 30 : 50;
    const std::uint64_t roll = rng.below(100);

    OrderMsg msg{};
    bool chosen = false;

    if (roll < cancel_pct) {
      if (const Live* ref = pick_live()) {
        msg = OrderMsg{ref->id, 0, 0, MsgType::Cancel, ref->side};
        chosen = true;
      }
    } else if (roll < cancel_pct + 8) {
      if (Live* ref = pick_live()) {
        const Qty open = shadow.open_qty(ref->id);
        if (rng.below(2) == 0 && open > 1) {
          // smaller qty, same price (keeps its place in the queue)
          const Qty smaller = static_cast<Qty>(1 + rng.below(open - 1));
          msg = OrderMsg{ref->id, ref->price, smaller, MsgType::Modify, ref->side};
        } else {
          // move it 1-2 ticks, this one loses priority and might trade
          const Price delta = 1 + offset(2);
          const Price moved = rng.below(2) == 0 ? ref->price + delta : ref->price - delta;
          ref->price = in_band(moved);
          msg = OrderMsg{ref->id, ref->price, random_qty(), MsgType::Modify, ref->side};
        }
        chosen = true;
      }
    } else if (roll < cancel_pct + 10) {
      const Side side = random_side();
      msg = OrderMsg{next_id++, aggressive_price(side), random_qty(), MsgType::Ioc, side};
      chosen = true;
    } else if (roll < cancel_pct + 11) {
      msg = OrderMsg{next_id++, 0, random_qty(), MsgType::Market, random_side()};
      chosen = true;
    }

    if (!chosen) {
      // plain limit order. also where we end up if there was nothing to
      // cancel/modify
      const Side side = random_side();
      const Price price =
          rng.below(100) < 3 ? aggressive_price(side) : passive_price(side);
      msg = OrderMsg{next_id++, price, random_qty(), MsgType::Limit, side};
      live.push_back(Live{msg.id, side, price});
    }

    apply(shadow, msg);
    out.push_back(msg);
  }
  return out;
}

}  // namespace lob
