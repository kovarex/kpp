// A member named behind `decltype(other)::` is of the class the decltype names, never of the object the code runs on:
// `&decltype(other)::field` is a pointer to member, and no `this->` is written before it.
struct Pair
{
  int field = 5;
  int other = 7;
  int read(const Pair& second) const
  {
    Pair copy = second;
    auto member = &decltype(copy)::field;
    int Pair::* last = &decltype(copy)::other;
    return copy.*member * 10 + field + copy.*last + int(sizeof(decltype(copy)::field)) + int(sizeof(field));
  }
};
int main()
{
  Pair a, b;
  b.field = 3;
  return a.read(b) == 30 + 5 + 7 + 4 + 4 ? 0 : 1;
}
