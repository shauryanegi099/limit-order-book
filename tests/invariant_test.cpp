#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "lob/apply.hpp"
#include "lob/map_book.hpp"
#include "lob/types.hpp"
#include "lob/workload.hpp"

namespace {

using lob::MsgType;
using lob::OrderMsg;
using lob::Side;
using lob::Trade;

struct Recorder {
  std::vector<Trade> trades;
  void on_trade(const Trade& t) { trades.push_back(t); }
};

// no second book to diff against yet, so for now just throw random flow at it
// and check things that have to be true after every message
TEST(MapBookInvariants, RandomFlow) {
  lob::WorkloadConfig cfg;
  cfg.messages = 200'000;
  cfg.target_resting = 2'000;
  const std::vector<OrderMsg> msgs = lob::make_workload(cfg);

  Recorder rec;
  lob::MapBook<Recorder> book(rec);
  std::size_t seen = 0;

  for (const OrderMsg& msg : msgs) {
    lob::apply(book, msg);

    // never crossed. if bid >= ask something should have traded and didn't
    const auto bid = book.best_bid();
    const auto ask = book.best_ask();
    if (bid && ask) {
      ASSERT_LT(*bid, *ask);
    }

    for (; seen < rec.trades.size(); ++seen) {
      const Trade& t = rec.trades[seen];
      ASSERT_GT(t.qty, 0u);
      ASSERT_EQ(t.taker_id, msg.id);
      ASSERT_NE(t.maker_id, t.taker_id);
      // buy never pays more than its limit, sell never gets less
      if (msg.type == MsgType::Limit || msg.type == MsgType::Ioc ||
          msg.type == MsgType::Modify) {
        if (t.taker_side == Side::Buy) {
          ASSERT_LE(t.price, msg.price);
        } else {
          ASSERT_GE(t.price, msg.price);
        }
      }
    }
  }
  EXPECT_GT(rec.trades.size(), 0u) << "workload produced no trades";
}

std::uint64_t fingerprint(const std::vector<OrderMsg>& msgs) {
  std::uint64_t h = 0xCBF29CE484222325ULL;  // fnv-1a
  const auto mix = [&h](std::uint64_t v) {
    h ^= v;
    h *= 0x100000001B3ULL;
  };
  for (const OrderMsg& m : msgs) {
    mix(m.id);
    mix(static_cast<std::uint64_t>(m.price));
    mix(m.qty);
    mix(static_cast<std::uint64_t>(m.type));
    mix(static_cast<std::uint64_t>(m.side));
  }
  return h;
}

TEST(Workload, SameSeed) {
  lob::WorkloadConfig cfg;
  cfg.messages = 50'000;
  EXPECT_EQ(fingerprint(lob::make_workload(cfg)),
            fingerprint(lob::make_workload(cfg)));
}

TEST(Workload, DifferentSeed) {
  lob::WorkloadConfig a;
  a.messages = 50'000;
  lob::WorkloadConfig b = a;
  b.seed = 43;
  EXPECT_NE(fingerprint(lob::make_workload(a)),
            fingerprint(lob::make_workload(b)));
}

TEST(Workload, PricesInBand) {
  lob::WorkloadConfig cfg;
  cfg.messages = 200'000;
  for (const OrderMsg& m : lob::make_workload(cfg)) {
    if (m.type == MsgType::Limit || m.type == MsgType::Ioc ||
        m.type == MsgType::Modify) {
      ASSERT_GE(m.price, cfg.min_price);
      ASSERT_LE(m.price, cfg.max_price);
    }
  }
}

}  // namespace
