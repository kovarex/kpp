// A static data member defined with names in parentheses, `const Style Widget::plain(BASE, Mode::Plain);`, is an object,
// not a function whose parameters have no names: the names are variables, looked up in the class first ([basic.lookup.unqual]).
// (OpenColorIO's GradingHueCurve.cpp and GradingRGBCurve.cpp, `const GradingBSplineCurveImpl
// GradingRGBCurveImpl::Default(DefaultCtrl, BSplineType::B_SPLINE);`: "'DefaultCtrl' is a variable, not a type".)
namespace lib {

enum class Mode { Plain, Bold };

struct Style {
  int size = 0;
  Mode mode = Mode::Plain;
  Style(int size, Mode mode) : size(size), mode(mode) {}
  explicit Style(int size) : size(size) {}
};

static const int BASE = 5;

struct Widget {
  enum Size { WIDE = 9 };
  static const Style plain;
  static const Style bold;
  static int area(Style style);
};

const Style Widget::plain(BASE);
const Style Widget::bold(WIDE, Mode::Bold);

int Widget::area(Style style) { return style.size * style.size; }

}

const lib::Mode MODE = lib::Mode::Bold;
lib::Style other(lib::BASE, MODE);

int main() {
  if (lib::Widget::plain.size != 5 || lib::Widget::plain.mode != lib::Mode::Plain) return 1;
  if (lib::Widget::bold.size != 9 || lib::Widget::bold.mode != lib::Mode::Bold) return 2;
  return lib::Widget::area(lib::Widget::plain) == 25 && other.mode == MODE ? 0 : 3;
}
