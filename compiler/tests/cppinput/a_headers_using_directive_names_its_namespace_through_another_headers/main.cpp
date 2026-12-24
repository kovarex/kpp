// cppinput: a header's using-directive at file scope names its namespace through another header's before it
#include "view.h"
int here() { return step() + scale(); }
int main()
{
  Board board;
  return viewed(board) == 93 && here() == 13 && view::half() == 5 && fromOther() == 7 ? 0 : 1;
}
