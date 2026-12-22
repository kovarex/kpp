// cppinput: an object at namespace scope, or a static data member defined there, whose parenthesized arguments are no parameters: a
// product `Width * Count * 2`, a later `sizeof(float)`, `++steps`, `-Height`; the functions declared beside them stay functions
struct Point { int x, y; Point(int x, int y) : x(x), y(y) {} };
struct Size { int bytes; Size(int kind, unsigned long size) : bytes(int(size) + kind) {} };
template<class T> struct Global { T value; template<class... A> Global(A... a) : value(a...) {} };
struct Key { int a, b; Key(int a, int b) : a(a), b(b) {} };
enum Kind { First = 100, Second = 200 };
static const int Width = 3, Height = 4, Count = 5;
struct Shader { static const Point Texels; static const Point Others; };
const Point Shader::Texels(Width * Count * 2, Height * Count * 2);
const Point Shader::Others(Width* Count + 1, Height* Count);
const Global<Size> kept(First, sizeof(float));
const Global<Size> keptToo(Second, alignof(double));
int steps = 0;
Key first(Width, ++steps);
Key second(Width, -Height);
Key third(Width, !steps);
Key fourth(Width, ~0);
template<bool Low> struct Histogram { static const Point Texels; };
template<> const Point Histogram<true>::Texels(Width* Count * 3, Height* Count * 3);
template<> const Point Histogram<false>::Texels(Width* Count * 4, Height * Count * 4);
int product(int* a, Point* (*make)(int), int Shader::* member = nullptr);
int main()
{
  Key local(Width, ++steps);
  return Shader::Texels.x == 30 && Shader::Texels.y == 40 && Shader::Others.x == 16 && Shader::Others.y == 20 && kept.value.bytes == 104 &&
           keptToo.value.bytes == 208 && first.b == 1 && second.b == -4 && third.b == 0 && fourth.b == -1 && Histogram<true>::Texels.x == 45 &&
           Histogram<false>::Texels.y == 80 && local.b == 2 ? 0 : 1;
}
