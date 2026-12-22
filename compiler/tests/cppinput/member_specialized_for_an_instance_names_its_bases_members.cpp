// cppinput: a member of a class template specialized for one instance, `template <> int Composed<float>::kind() const {...}`: its bare names find the members of the instance's bases, which no template's do, before a global of the name: a base through the arguments, a specialized base, a base that is an argument, and the bases of a class nested in the instance
int counter = 1000;
int number = 2000;
int pick(int v) { return v + 5000; }
struct Item { long long a = 1; long long b = 2; };
enum Global { TrackFloat = 77 };
struct TrackBase
{
  enum TrackType { TrackNone, TrackFloat };
  static int counter;
  static int pick(int v) { return v + 1; }
  int twice() const { return number * 2; }
  int number = 5;
};
int TrackBase::counter = 9;
int twice() { return 3000; }
template <typename T> struct Track : TrackBase { using Item = T; T value = T(); };
template <> struct Track<char> { using Item = short; static constexpr int counter = 40; };
template <typename T> struct Composed : Track<T>
{
  int kind() const;
  int size() const { return int(sizeof(Item)); } // (a template's: the global Item)
  static int made;
  struct Inner : Track<T> { int kind() const; };
};
template <typename T> struct Over : T { int get() const; };
struct Own { int own = 6; int counter = 7; };
template <> int Composed<float>::kind() const
{
  Item i = 2;
  auto add = [&](int v) { return v + counter + number; };
  return int(i) + int(sizeof(Item)) * 10 + TrackFloat * 100 + counter * 1000 + pick(1) * 10000 + twice() * 100000 + add(1) * 10000000;
}
template <> int Composed<char>::kind() const { return int(sizeof(Item)) + counter; }
template <> int Composed<float>::made = counter + int(sizeof(Item)) * 100;
template <> int Composed<float>::Inner::kind() const { return int(sizeof(Item)) + number * 10 + counter * 100; }
template <> int Over<Own>::get() const { return own * 10 + counter; }
int main()
{
  bool right = Composed<float>().kind() == 151029142;
  right = right && Composed<char>().kind() == 42 && Composed<float>().size() == 16 && Composed<float>::made == 409;
  right = right && Composed<float>::Inner().kind() == 954 && Over<Own>().get() == 67;
  return right ? 0 : 1;
}
