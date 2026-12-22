// cppinput: a source file's function defined out of its namespace's block, `static int util::pick(int value) {...}`, is its file's
// own as one in the block is: written private in a block of its own, one for those after one another (Unreal's
// GenericConfigRules.cpp); and so is one that no other file declares, which a bare call of another file would find. One
// that a header declares, or that nothing the conversion sees declares, stays the program's
#include "util.h"
#include "wide.h"
namespace util
{
  static int pick(int value, int by = 3);
  static int steps(int value);
  template<typename T> static T twice(T value);
  struct Row { int cells; };
  static Row* rowOf(int cells);
  namespace deep { static int depth(int value); }
}
namespace text { static int lengthOf(int value); }

static int util::pick(int value, int by) { return value * by + steps(value); }

// (the steps)
static int util::steps(int value)
{
  return value + 1;
};

template<typename T>
static T util::twice(T value) { return value + value; }
static util::Row* util::rowOf(int cells)
{
  static Row row;
  row.cells = cells;
  return &row;
}
static int util::deep::depth(int value) { return pick(value) + 100; }
static int text::lengthOf(int value) { return value + 9; }

int main()
{
  if (util::pick(2) != 9 || util::pick(2, 5) != 13 || util::twice(4) != 8 || util::rowOf(6)->cells != 6)
    return 1;
  if (util::deep::depth(1) != 105 || text::lengthOf(1) != 10)
    return 2;
  if (outer::util::pick(1) != 41 || outer::util::modeOf(2) != outer::util::Mode::Two || outer::util::sizeOf(5) != 15)
    return 4;
  return fromOther() == 1007 && fromThird() == 52 ? 0 : 3;
}
