#pragma once
namespace lib
{
enum class Kind { Small, Large };
class Handle
{
public:
  explicit Handle(int value) : value(value) {}
  int check() const;
  // Found only by an argument of the class: lib has no nameOf for a file that sees no other declaration of it.
  friend const char* nameOf(const Handle& handle);
  int value;
};
int otherWidth();
// (found in lib by a using-directive)
namespace calc { int divideOf(double value); }
using namespace calc;
}
const char* nameOf(lib::Kind kind);
int widthOf(int value);
int depthOf(int value);
struct Box { int size; };
int volumeOf(const Box& box);
namespace deep
{
struct Shape { int size; };
int areaOf(const Shape& shape);
int markOf(int value);
int spanOf(const Shape& shape);
}
int markOf(const deep::Shape& shape);
namespace flat { int spanOf(int value); int lineOf(double value); }
// Its friend is found only by an argument of the class, and called before the template.
struct Name
{
  int size;
  friend int hashOf(Name name) { return name.size + 7; }
};
template <class T> int hashOf(T value) { return int(value) + 70; }
