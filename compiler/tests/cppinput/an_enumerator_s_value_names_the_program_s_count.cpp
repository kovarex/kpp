// cppinput: a constant named count, which kpp gives every enumeration too, in the value of an enumerator: of the file, a namespace, a class, a class template and a function
constexpr int count = 5;
enum class Own : int { a = count, b = 2 };
enum Plain { p = count, q = count + 1 };
namespace shapes
{
  constexpr int count = 9;
  enum class Kind : int { first = count, second = shapes::count + 1, third = ::count };
}
struct Holder
{
  static constexpr int count = 3;
  enum class In : int { one = count, two };
};
template<typename T> struct Of
{
  static constexpr int count = int(sizeof(T));
  enum class In : int { one = count, two };
};
template<int count> struct Given
{
  enum class In : int { one = count, two };
};

int main()
{
  enum class Mine : int { x = count, y = 1 };
  if (int(Own::a) != 5)
    return 1;
  if (int(p) != 5 || int(q) != 6)
    return 2;
  if (int(shapes::Kind::first) != 9 || int(shapes::Kind::second) != 10 || int(shapes::Kind::third) != 5)
    return 3;
  if (int(Holder::In::one) != 3 || int(Holder::In::two) != 4)
    return 4;
  if (int(Of<char>::In::one) != 1 || int(Of<int>::In::one) != 4)
    return 5;
  if (int(Given<7>::In::one) != 7 || int(Given<7>::In::two) != 8)
    return 6;
  return int(Mine::x) == 5 ? 0 : 7;
}
