#include "token.h"

namespace app::parser {
// declared here, closer than the directive's Word: C++ finds this one
int Word = 7;

int use()
{
  Cursor cursor;
  TokenType type = cursor.type();
  switch (type) {
    case Number:
      return kind() * 10 + 2;
    case Invalid:
    case lexit::Word:
    case Assign:
      return 0;
  }
  return 0;
}

int word() { return Word; }

int identified(const Cursor &cursor) { return cursor.own_id() * 10 + id; }
}  // namespace app::parser

namespace app::parser {
enum class Shape { Number, Word = 6 };
enum Plain { Invalid2, Assign2 = Number };
int shape() { return int(Shape::Word) + int(Assign2); }
}  // namespace app::parser
