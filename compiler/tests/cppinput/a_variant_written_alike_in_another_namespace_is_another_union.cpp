// Anonymous std::variant types whose alternatives are written alike but name other types where each is written:
// `std::variant<Item, char>` in namespace geo, which declares an Item of its own, and in the global namespace are two
// types, two unions, and so are `std::variant<Thing, char>` under `using namespace one;` and under `using namespace
// two;`. Written as geo's from outside (`std::variant<geo::Item, char>`) it is geo's again, as a member of those
// alternatives in geo is, and an alias of geo's; and a class's own name is the class (`Box *` in Box and outside it).
// They were one union, the first use's alternatives, without an error: the global variant's default value was a
// geo::Item (2, not 1), a global variant's of an alias's spelling in geo (`std::variant<Item, int>`) too, and two's
// variant's was one's Thing (5, not 6).
#include <cstdio>
#include <variant>

struct Item {
  int v = 1;
};

namespace geo {
struct Item {
  int v = 2;
};

std::variant<Item, char> first_value;

struct Holder {
  std::variant<Item, char> held;
};

using ItemOrNumber = std::variant<Item, int>;

static int first_body()
{
  std::variant<Item, char> z;
  return std::get<Item>(z).v;
}

int read(const std::variant<Item, char> &value)
{
  return std::get<Item>(value).v;
}
}  // namespace geo

std::variant<Item, char> second_value;
std::variant<Item, int> second_number;

struct Holder2 {
  std::variant<Item, char> held;
};

static int second_body()
{
  std::variant<Item, char> z;
  return std::get<Item>(z).v;
}

static int read_global(const std::variant<Item, char> &value)
{
  return std::get<Item>(value).v;
}

static int read_geo(const std::variant<geo::Item, char> &value)
{
  return geo::read(value);
}

static int read_alias(const std::variant<geo::Item, int> &value)
{
  return std::get<geo::Item>(value).v;
}

struct Box {
  int size = 4;
  static int size_of(const std::variant<Box *, int> &value)
  {
    return std::get<Box *>(value)->size;
  }
};

static int box_size(std::variant<Box *, int> value)
{
  return Box::size_of(value);
}

namespace one {
struct Thing {
  int v = 5;
};
}  // namespace one

namespace two {
struct Thing {
  int v = 6;
};
}  // namespace two

namespace user1 {
using namespace one;
static int first_thing()
{
  std::variant<Thing, char> z;
  return std::get<Thing>(z).v;
}
}  // namespace user1

namespace user2 {
using namespace two;
std::variant<Thing, char> second_thing;
}  // namespace user2

int main()
{
  geo::Holder holder;
  Holder2 holder2;
  geo::ItemOrNumber number;
  Box box;
  printf("%d %d %d %d %d %d\n", std::get<geo::Item>(geo::first_value).v, std::get<Item>(second_value).v, geo::first_body(),
         second_body(), geo::read(holder.held), read_global(holder2.held));
  printf("%d %d %d %d %d\n", read_geo(geo::first_value), read_geo(holder.held), read_alias(number),
         std::get<Item>(second_number).v, box_size(&box));
  printf("%d %d\n", user1::first_thing(), std::get<two::Thing>(user2::second_thing).v);
  return 0;
}
