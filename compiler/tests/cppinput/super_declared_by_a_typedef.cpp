// cppinput: `typedef Base super;` is `using super = Base;`: kpp's own super where Base is the first base, else its uses
// name the class (until 2026-12-29 the typedef stayed, and kpp lets nothing declare super)
struct Base
{
  Base(int number) : number(number) {}
  virtual ~Base() = default;
  virtual int value() const { return number; }
  int number;
};
struct Second
{
  int value() const { return 100; }
};
struct Heir : Base
{
  typedef Base super;
  Heir(int number) : super(number + 1) {}
  int value() const override { return super::value() * 2; }
};
struct Both : Heir, Second
{
  typedef Second super;
  Both() : Heir(3) {}
  int value() const override { return super::value() + Heir::value(); }
};
template <typename T>
struct Of : T
{
  typedef T super;
  Of() : super(20) {}
  int value() const override { return super::value() + 1; }
};
struct Grandchild : Heir
{
  typedef Base super;
  Grandchild() : Heir(1) {}
  int value() const override { return super::value(); }
};

int main()
{
  Heir heir(4);
  Both both;
  Of<Heir> of;
  Grandchild grandchild;
  return heir.value() == 10 && both.value() == 108 && of.value() == 43 && grandchild.value() == 2 ? 0 : 1;
}
