#pragma once

#include "lob/types.hpp"

namespace lob {

// msg -> book call. bench, workload generator and tests all go through this
// so every book implementation gets driven the exact same way
template <typename Book>
Status apply(Book& book, const OrderMsg& msg) {
  switch (msg.type) {
    case MsgType::Limit:
      return book.add_limit(msg.id, msg.side, msg.price, msg.qty);
    case MsgType::Market:
      return book.add_market(msg.id, msg.side, msg.qty);
    case MsgType::Ioc:
      return book.add_ioc(msg.id, msg.side, msg.price, msg.qty);
    case MsgType::Cancel:
      return book.cancel(msg.id);
    case MsgType::Modify:
      return book.modify(msg.id, msg.price, msg.qty);
  }
  __builtin_unreachable();  // all enum values handled above
}

}  // namespace lob
