#include "part.h"
#include "lib.h"
using namespace imperial;
using imperial::width;
namespace units = imperial::exact;
namespace
{
struct Item
{
  float amount;
  float member() const;
};
float Item::member() const { return amount + 11; }
float kind() { return 2.5f; }
template<typename T> struct Held { float amount; };
template<> struct Held<char> { float amount; };
}
struct Unit { float amount; };
using Amount = float;
static float own(char value) { return value == 'a' ? 5.5f : 0; }
const float LIMIT = 6.5f;
static float state = 7.5f;
std::string part()
{
  Item item{1.5f};
  Unit unit{3.5f};
  Amount alias = 4.5f;
  Size size{8.5f};
  Held<int> held{10.5f};
  Held<char> special{11.5f};
  units::Weight weight{13.5f};
  std::string text = "item " + std::to_string(item.amount) + " kind " + std::to_string(kind()) + " unit " + std::to_string(unit.amount);
  text += " alias " + std::to_string(alias) + " own " + std::to_string(own('a')) + " constant " + std::to_string(LIMIT);
  text += " state " + std::to_string(state) + " directive " + std::to_string(size.amount) + " declaration " + std::to_string(width());
  text += " template " + std::to_string(held.amount) + " special " + std::to_string(special.amount) + " member " + std::to_string(item.member());
  return text + " weight " + std::to_string(weight.amount);
}
