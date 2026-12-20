// cppinput: a header's using-directive at file scope (ThorVG's tvgCommon.h, `using namespace tvg;`) reaches the
// translation units that read the header in C++, and in kpp, whose program is one, every file: other.cpp's `scale(3)`
// took vg's `int scale(int)`, 30, beside its own `double scale(double)`, 1.5, silently, and la's and vg's Matrix
// clashed where a file reads one of them. It is written private, and each file that reads the header (vgShape.h and
// vgShape.cpp; solve.cpp, la.h's) writes it private at its start. So is a header's using-declaration at file scope (glog's role, fmt.h's `using fmtlib::width;`), which other.cpp's
// `width(2)` took the same way (102).
int shape_value();
int width_value();
double solve();
double halved();
double widened();

int main()
{
  // trace 2, scale(3) 30, scaled(4) 5, Success 100; width(1) 101, widest() 105
  return shape_value() == 137 && width_value() == 206 && solve() == 4.0 && halved() == 1.5 && widened() == 2.0 ? 0 : 1;
}
