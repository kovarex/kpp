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
}
const char* nameOf(lib::Kind kind);
int widthOf(int value);
int depthOf(int value);
