#pragma once

#include <cstdint>

namespace lob {

using OrderId = std::uint64_t;
using Price = std::int64_t;  // ticks. no doubles anywhere near a price
using Qty = std::uint32_t;   // ITCH shares field is 4 bytes so this is enough

enum class Side : std::uint8_t { Buy, Sell };

// what every book call returns.
// NOTE: qty gets checked before the id. keep it that way, the fuzz test
// compares statuses between the two books so the order of the checks matters
enum class Status : std::uint8_t { Ok, DuplicateId, UnknownId, InvalidQty };

struct Trade {
  OrderId maker_id;  // resting order
  OrderId taker_id;  // incoming order
  Price price;       // maker's price, always
  Qty qty;
  Side taker_side;

  friend bool operator==(const Trade&, const Trade&) = default;
};

// book calls listener.on_trade(t) once per fill.
// do NOT call back into the book from on_trade, it is halfway through matching
template <typename L>
concept TradeListener = requires(L& listener, const Trade& trade) {
  listener.on_trade(trade);
};

enum class MsgType : std::uint8_t { Limit, Market, Ioc, Cancel, Modify };

// one inbound message. plain struct so I can pregenerate a big vector of them
// for the bench (and push them through the ring buffer later)
//   Limit / Ioc : id side price qty
//   Market      : id side qty
//   Cancel      : id
//   Modify      : id price qty     qty = new open qty, not a delta
struct OrderMsg {
  OrderId id;
  Price price;
  Qty qty;
  MsgType type;
  Side side;
};

}  // namespace lob
