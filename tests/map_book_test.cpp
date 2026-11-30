#include <gtest/gtest.h>

#include <optional>
#include <ostream>
#include <vector>

#include "lob/map_book.hpp"
#include "lob/types.hpp"

namespace lob {
// without this gtest dumps a Trade as raw bytes when a test fails
void PrintTo(const Trade& t, std::ostream* os) {
  *os << "Trade{maker=" << t.maker_id << " taker=" << t.taker_id
      << " price=" << t.price << " qty=" << t.qty
      << " taker_side=" << (t.taker_side == Side::Buy ? "Buy" : "Sell") << "}";
}
}  // namespace lob

namespace {

using lob::Side;
using lob::Status;
using lob::Trade;

struct Recorder {
  std::vector<Trade> trades;
  void on_trade(const Trade& t) { trades.push_back(t); }
};

class MapBookTest : public ::testing::Test {
 protected:
  Recorder rec;
  lob::MapBook<Recorder> book{rec};
};

TEST_F(MapBookTest, EmptyBook) {
  EXPECT_EQ(book.best_bid(), std::nullopt);
  EXPECT_EQ(book.best_ask(), std::nullopt);
  EXPECT_EQ(book.order_count(), 0u);
}

TEST_F(MapBookTest, RestsWhenNoCross) {
  EXPECT_EQ(book.add_limit(1, Side::Buy, 100, 10), Status::Ok);
  EXPECT_EQ(book.add_limit(2, Side::Sell, 101, 20), Status::Ok);

  EXPECT_TRUE(rec.trades.empty());
  EXPECT_EQ(book.best_bid(), 100);
  EXPECT_EQ(book.best_ask(), 101);
  EXPECT_EQ(book.open_qty(1), 10u);
  EXPECT_EQ(book.open_qty(2), 20u);
}

TEST_F(MapBookTest, BestBidAsk) {
  book.add_limit(1, Side::Buy, 98, 1);
  book.add_limit(2, Side::Buy, 100, 1);
  book.add_limit(3, Side::Buy, 99, 1);
  book.add_limit(4, Side::Sell, 105, 1);
  book.add_limit(5, Side::Sell, 103, 1);
  book.add_limit(6, Side::Sell, 104, 1);

  EXPECT_EQ(book.best_bid(), 100);
  EXPECT_EQ(book.best_ask(), 103);
  EXPECT_EQ(book.level_count(Side::Buy), 3u);
  EXPECT_EQ(book.level_count(Side::Sell), 3u);
}

TEST_F(MapBookTest, CrossAtSamePrice) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Buy, 100, 10);

  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 2, 100, 10, Side::Buy}));
  EXPECT_EQ(book.order_count(), 0u);
}

TEST_F(MapBookTest, NoCrossOneTickBelow) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Buy, 99, 10);

  EXPECT_TRUE(rec.trades.empty());
  EXPECT_EQ(book.order_count(), 2u);
}

TEST_F(MapBookTest, TradeAtMakerPrice) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Buy, 105, 10);  // willing to pay 105, pays 100

  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(rec.trades[0].price, 100);
}

TEST_F(MapBookTest, PricePriority) {
  book.add_limit(1, Side::Sell, 102, 10);  // older but worse
  book.add_limit(2, Side::Sell, 101, 10);  // newer but better
  book.add_limit(3, Side::Buy, 102, 15);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0], (Trade{2, 3, 101, 10, Side::Buy}));
  EXPECT_EQ(rec.trades[1], (Trade{1, 3, 102, 5, Side::Buy}));
  EXPECT_EQ(book.open_qty(1), 5u);
}

TEST_F(MapBookTest, TimePriority) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 100, 10);
  book.add_limit(3, Side::Sell, 100, 10);
  book.add_limit(4, Side::Buy, 100, 15);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 4, 100, 10, Side::Buy}));
  EXPECT_EQ(rec.trades[1], (Trade{2, 4, 100, 5, Side::Buy}));
  EXPECT_EQ(book.open_qty(2), 5u);
  EXPECT_EQ(book.open_qty(3), 10u);
}

TEST_F(MapBookTest, SellHitsHighestBid) {
  book.add_limit(1, Side::Buy, 99, 10);
  book.add_limit(2, Side::Buy, 100, 10);
  book.add_limit(3, Side::Sell, 99, 15);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0], (Trade{2, 3, 100, 10, Side::Sell}));
  EXPECT_EQ(rec.trades[1], (Trade{1, 3, 99, 5, Side::Sell}));
}

TEST_F(MapBookTest, PartialFillRests) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Buy, 101, 25);

  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(book.open_qty(2), 15u);
  EXPECT_EQ(book.best_bid(), 101);  // rests at its own limit, not the fill price
  EXPECT_EQ(book.best_ask(), std::nullopt);
}

TEST_F(MapBookTest, SweepStopsAtLimit) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 101, 10);
  book.add_limit(3, Side::Sell, 102, 10);
  book.add_limit(4, Side::Buy, 101, 100);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(book.best_ask(), 102);
  EXPECT_EQ(book.best_bid(), 101);
  EXPECT_EQ(book.open_qty(4), 80u);
}

TEST_F(MapBookTest, IocPartialFill) {
  book.add_limit(1, Side::Sell, 100, 10);
  EXPECT_EQ(book.add_ioc(2, Side::Buy, 100, 25), Status::Ok);

  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 2, 100, 10, Side::Buy}));
  EXPECT_EQ(book.open_qty(2), 0u);
  EXPECT_EQ(book.best_bid(), std::nullopt);
  EXPECT_EQ(book.order_count(), 0u);
}

TEST_F(MapBookTest, IocNoCross) {
  book.add_limit(1, Side::Sell, 100, 10);
  EXPECT_EQ(book.add_ioc(2, Side::Buy, 99, 10), Status::Ok);

  EXPECT_TRUE(rec.trades.empty());
  EXPECT_EQ(book.order_count(), 1u);
}

TEST_F(MapBookTest, MarketBuy) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 500, 10);
  EXPECT_EQ(book.add_market(3, Side::Buy, 15), Status::Ok);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 3, 100, 10, Side::Buy}));
  EXPECT_EQ(rec.trades[1], (Trade{2, 3, 500, 5, Side::Buy}));
  EXPECT_EQ(book.open_qty(2), 5u);
}

TEST_F(MapBookTest, MarketSell) {
  book.add_limit(1, Side::Buy, 100, 10);
  book.add_limit(2, Side::Buy, 1, 10);
  book.add_market(3, Side::Sell, 20);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[1], (Trade{2, 3, 1, 10, Side::Sell}));
  EXPECT_EQ(book.order_count(), 0u);
}

TEST_F(MapBookTest, MarketOnEmptyBook) {
  EXPECT_EQ(book.add_market(1, Side::Buy, 10), Status::Ok);

  EXPECT_TRUE(rec.trades.empty());
  EXPECT_EQ(book.order_count(), 0u);
  EXPECT_EQ(book.best_bid(), std::nullopt);
}

TEST_F(MapBookTest, Cancel) {
  book.add_limit(1, Side::Buy, 100, 10);
  book.add_limit(2, Side::Buy, 99, 10);
  EXPECT_EQ(book.cancel(1), Status::Ok);

  EXPECT_EQ(book.best_bid(), 99);
  EXPECT_EQ(book.level_count(Side::Buy), 1u);
  EXPECT_EQ(book.open_qty(1), 0u);
}

TEST_F(MapBookTest, CancelMiddleOfQueue) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 100, 10);
  book.add_limit(3, Side::Sell, 100, 10);
  book.cancel(2);
  book.add_limit(4, Side::Buy, 100, 20);

  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0].maker_id, 1u);
  EXPECT_EQ(rec.trades[1].maker_id, 3u);
}

TEST_F(MapBookTest, CancelUnknown) {
  EXPECT_EQ(book.cancel(42), Status::UnknownId);
}

TEST_F(MapBookTest, CancelAfterFill) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Buy, 100, 10);
  EXPECT_EQ(book.cancel(1), Status::UnknownId);
}

TEST_F(MapBookTest, CancelTwice) {
  book.add_limit(1, Side::Buy, 100, 10);
  EXPECT_EQ(book.cancel(1), Status::Ok);
  EXPECT_EQ(book.cancel(1), Status::UnknownId);
}

TEST_F(MapBookTest, ModifyDownKeepsPriority) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 100, 10);
  EXPECT_EQ(book.modify(1, 100, 4), Status::Ok);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 14u);

  book.add_limit(3, Side::Buy, 100, 5);
  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 3, 100, 4, Side::Buy}));  // still first
  EXPECT_EQ(rec.trades[1], (Trade{2, 3, 100, 1, Side::Buy}));
}

// same thing on the bid side, the buy and sell paths are separate code
TEST_F(MapBookTest, ModifyDownBuySide) {
  book.add_limit(1, Side::Buy, 100, 10);
  book.add_limit(2, Side::Buy, 100, 10);
  EXPECT_EQ(book.modify(1, 100, 3), Status::Ok);
  EXPECT_EQ(book.volume_at(Side::Buy, 100), 13u);

  book.add_limit(3, Side::Sell, 100, 5);
  ASSERT_EQ(rec.trades.size(), 2u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 3, 100, 3, Side::Sell}));
  EXPECT_EQ(rec.trades[1], (Trade{2, 3, 100, 2, Side::Sell}));
  EXPECT_EQ(book.volume_at(Side::Buy, 100), 8u);
}

TEST_F(MapBookTest, CancelSellSide) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 100, 7);
  book.add_limit(3, Side::Sell, 101, 5);
  EXPECT_EQ(book.cancel(1), Status::Ok);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 7u);
  book.cancel(2);
  EXPECT_EQ(book.best_ask(), 101);
  EXPECT_EQ(book.level_count(Side::Sell), 1u);
}

TEST_F(MapBookTest, ModifyUpLosesPriority) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 100, 10);
  EXPECT_EQ(book.modify(1, 100, 11), Status::Ok);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 21u);

  book.add_limit(3, Side::Buy, 100, 5);
  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(rec.trades[0].maker_id, 2u);  // order 1 went to the back
}

TEST_F(MapBookTest, ModifyPrice) {
  book.add_limit(1, Side::Sell, 101, 10);
  book.add_limit(2, Side::Sell, 100, 10);
  EXPECT_EQ(book.modify(1, 100, 10), Status::Ok);

  EXPECT_EQ(book.volume_at(Side::Sell, 101), 0u);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 20u);
  EXPECT_EQ(book.level_count(Side::Sell), 1u);

  book.add_limit(3, Side::Buy, 100, 5);
  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(rec.trades[0].maker_id, 2u);
}

TEST_F(MapBookTest, ModifyIntoCross) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Buy, 95, 10);
  EXPECT_EQ(book.modify(2, 100, 6), Status::Ok);

  ASSERT_EQ(rec.trades.size(), 1u);
  EXPECT_EQ(rec.trades[0], (Trade{1, 2, 100, 6, Side::Buy}));
  EXPECT_EQ(book.open_qty(2), 0u);
  EXPECT_EQ(book.open_qty(1), 4u);
}

TEST_F(MapBookTest, ModifyUnknown) {
  EXPECT_EQ(book.modify(42, 100, 10), Status::UnknownId);
}

TEST_F(MapBookTest, ModifyZeroQty) {
  book.add_limit(1, Side::Buy, 100, 10);
  EXPECT_EQ(book.modify(1, 100, 0), Status::InvalidQty);
  EXPECT_EQ(book.open_qty(1), 10u);
}

TEST_F(MapBookTest, ZeroQty) {
  EXPECT_EQ(book.add_limit(1, Side::Buy, 100, 0), Status::InvalidQty);
  EXPECT_EQ(book.add_ioc(2, Side::Buy, 100, 0), Status::InvalidQty);
  EXPECT_EQ(book.add_market(3, Side::Buy, 0), Status::InvalidQty);
  EXPECT_EQ(book.order_count(), 0u);
}

TEST_F(MapBookTest, QtyCheckedBeforeId) {
  book.add_limit(1, Side::Buy, 100, 10);
  EXPECT_EQ(book.add_limit(1, Side::Buy, 100, 0), Status::InvalidQty);
  EXPECT_EQ(book.modify(42, 100, 0), Status::InvalidQty);
}

TEST_F(MapBookTest, DuplicateId) {
  book.add_limit(1, Side::Buy, 100, 10);
  EXPECT_EQ(book.add_limit(1, Side::Sell, 200, 5), Status::DuplicateId);
  EXPECT_EQ(book.add_ioc(1, Side::Sell, 100, 5), Status::DuplicateId);
  EXPECT_EQ(book.add_market(1, Side::Sell, 5), Status::DuplicateId);

  EXPECT_TRUE(rec.trades.empty());
  EXPECT_EQ(book.open_qty(1), 10u);
  EXPECT_EQ(book.order_count(), 1u);
}

TEST_F(MapBookTest, IdReuseAfterCancel) {
  book.add_limit(1, Side::Buy, 100, 10);
  book.cancel(1);
  EXPECT_EQ(book.add_limit(1, Side::Buy, 101, 10), Status::Ok);
  EXPECT_EQ(book.best_bid(), 101);
}

TEST_F(MapBookTest, VolumeAt) {
  book.add_limit(1, Side::Sell, 100, 10);
  book.add_limit(2, Side::Sell, 100, 20);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 30u);
  EXPECT_EQ(book.volume_at(Side::Buy, 100), 0u);

  book.add_ioc(3, Side::Buy, 100, 4);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 26u);

  book.cancel(2);
  EXPECT_EQ(book.volume_at(Side::Sell, 100), 6u);
}

}  // namespace
