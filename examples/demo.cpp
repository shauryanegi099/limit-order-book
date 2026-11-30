// tiny walkthrough so you can actually see the book doing something.
// prices are in ticks, 1 tick = 1 cent here.

#include <cstdio>

#include "lob/map_book.hpp"
#include "lob/types.hpp"

namespace {

struct PrintTrades {
  void on_trade(const lob::Trade& t) {
    std::printf("    TRADE  %u @ %.2f   (order #%llu hit resting order #%llu)\n",
                t.qty, static_cast<double>(t.price) / 100.0,
                static_cast<unsigned long long>(t.taker_id),
                static_cast<unsigned long long>(t.maker_id));
  }
};

using Book = lob::MapBook<PrintTrades>;

void print_book(const Book& book) {
  const auto bid = book.best_bid();
  const auto ask = book.best_ask();
  std::printf("\n      BIDS    price    ASKS\n");
  if (!bid && !ask) {
    std::printf("            (empty)\n\n");
    return;
  }
  // just walk some ticks either side of whatever is there, good enough for a demo
  const lob::Price top = (ask ? *ask : *bid) + 10;
  const lob::Price bottom = (bid ? *bid : *ask) - 10;
  for (lob::Price p = top; p >= bottom; --p) {
    const auto b = book.volume_at(lob::Side::Buy, p);
    const auto a = book.volume_at(lob::Side::Sell, p);
    if (b == 0 && a == 0) continue;
    if (b > 0) {
      std::printf("    %6llu   %6.2f\n", static_cast<unsigned long long>(b),
                  static_cast<double>(p) / 100.0);
    } else {
      std::printf("             %6.2f   %llu\n", static_cast<double>(p) / 100.0,
                  static_cast<unsigned long long>(a));
    }
  }
  std::printf("\n");
}

}  // namespace

int main() {
  using lob::Side;
  PrintTrades printer;
  Book book(printer);

  std::printf("1) five resting orders, nothing crosses yet\n");
  book.add_limit(1, Side::Sell, 1003, 100);
  book.add_limit(2, Side::Sell, 1002, 50);
  book.add_limit(3, Side::Sell, 1002, 70);  // same price as #2 but later
  book.add_limit(4, Side::Buy, 1000, 80);
  book.add_limit(5, Side::Buy, 999, 40);
  print_book(book);

  std::printf("2) order #6: buy 90 @ 10.02  -> takes #2 first (older), then part of #3\n");
  book.add_limit(6, Side::Buy, 1002, 90);
  print_book(book);

  std::printf("3) order #7: buy 200 @ 10.03 -> eats everything up to 10.03, rest sits as a bid\n");
  book.add_limit(7, Side::Buy, 1003, 200);
  print_book(book);

  std::printf("4) cancel #4, then market sell 150 (order #8)\n");
  book.cancel(4);
  book.add_market(8, Side::Sell, 150);
  print_book(book);

  std::printf("5) IOC buy 10 @ 9.00 (order #9) -> no seller that cheap, so it just disappears\n");
  book.add_ioc(9, Side::Buy, 900, 10);
  print_book(book);
  return 0;
}
