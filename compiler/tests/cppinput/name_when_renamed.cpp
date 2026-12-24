// cppinput: a C++ name `when` (OpenEXR's `void mathExcOn (int when)`) is renamed, as kpp's `when` is its conditional
// compilation: a parameter with a default, a local, a member, a function and a template's parameter
struct Event
{
  int when;
  explicit Event(int when) : when(when) {}
  int twice() const { return when * 2 + this->when; }
};

void enable(int* mask, int when = 4)
{
  if (when & 4)
    *mask |= when;
}

template<int when>
int constant()
{
  return when;
}

namespace clock_names
{
int when(int hour) { return hour + 1; }
}

int main()
{
  Event event(3);
  int when = event.when;
  when += clock_names::when(when);
  enable(&when);
  return when + event.twice() + constant<5>() == 21 ? 0 : 1;
}
