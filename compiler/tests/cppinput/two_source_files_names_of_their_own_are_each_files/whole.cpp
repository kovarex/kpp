#include "whole.h"
#include "lib.h"
using namespace metric;
using metric::width;
namespace units = metric::exact;
namespace
{
struct Item
{
  int amount;
  int member() const;
};
int Item::member() const { return amount + 11; }
int kind() { return 2; }
template<typename T> struct Held { int amount; };
template<> struct Held<char> { int amount; };
}
struct Unit { int amount; };
using Amount = int;
static int own(char value) { return value == 'a' ? 5 : 0; }
const int LIMIT = 6;
static int state = 7;
std::string whole()
{
  Item item{1};
  Unit unit{3};
  Amount alias = 4;
  Size size{8};
  Held<int> held{10};
  Held<char> special{11};
  units::Weight weight{13};
  std::string text = "item " + std::to_string(item.amount) + " kind " + std::to_string(kind()) + " unit " + std::to_string(unit.amount);
  text += " alias " + std::to_string(alias) + " own " + std::to_string(own('a')) + " constant " + std::to_string(LIMIT);
  text += " state " + std::to_string(state) + " directive " + std::to_string(size.amount) + " declaration " + std::to_string(width());
  text += " template " + std::to_string(held.amount) + " special " + std::to_string(special.amount) + " member " + std::to_string(item.member());
  return text + " weight " + std::to_string(weight.amount);
}
