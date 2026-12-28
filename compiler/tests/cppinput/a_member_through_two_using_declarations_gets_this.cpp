// cppinput: a member that the class has by a using-declaration where its base has it by one of its own is the object's as any other
// member: `this->index`, in the class and in a member function defined outside it, and where only the base's arguments tell which
// member the base's names. Until 2026-12-28 the name stayed bare, which kpp takes for no member.
struct Part { virtual ~Part() = default; int weight = 7; };
template<typename Owner>
class Slot : public Part
{
public:
  Slot(int i) : index(i) {}
  int place() const { return index; }
protected:
  int index;
};
template<typename Owner>
class OwnedSlot : public Slot<Owner>
{
public:
  using Base = Slot<Owner>;
  OwnedSlot(int i) : Base(i) {}
protected:
  using Base::index;
  Owner* owner() const { return nullptr; }
};
class Shelf
{
public:
  static int cost(int index) { return index * 10; }
};
class ShelfSlot final : public OwnedSlot<Shelf>
{
public:
  using Base = OwnedSlot<Shelf>;
  ShelfSlot(int i) : Base(i) {}
  int cost() const;
  int again() const { return Shelf::cost(index); }
protected:
  using Base::index;
  using Base::owner;
};
int ShelfSlot::cost() const
{
  return owner()->cost(index) + place() + weight;
}
// Which member `using T::count;` names, the base's arguments tell.
struct Counter { int count = 5; static int total() { return 6; } int twice(int n) const { return n * 2; } struct Item { int v = 7; }; enum { LIMIT = 8 }; };
template<typename T>
class Mixin : public T
{
protected:
  using T::count;
  using T::total;
  using T::twice;
  using typename T::Item;
  using T::LIMIT;
};
class Final : public Mixin<Counter>
{
  using Up = Mixin<Counter>;
  using Up::count;
  using Up::total;
  using Up::twice;
  using Up::Item;
  using Up::LIMIT;
public:
  int all() const { return count + total() + twice(1) + Item().v + LIMIT; }
};
// A type that a base brings, one of the template's parameter's, is no member: `Width(n)` makes one.
struct Narrow { using Width = short; int held = 9; };
template<typename Base>
struct Measured : public Base
{
  using typename Base::Width;
  using Base::held;
  int cut(int n) const { return Width(n) + this->held; }
};
int main()
{
  ShelfSlot s(4);
  Final f;
  return s.cost() == 40 + 4 + 7 && s.again() == 40 && f.all() == 28 && Measured<Narrow>().cut(65537) == 10 ? 0 : 1;
}
