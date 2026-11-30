// cppinput: a member function named bare in a static member function calls a static one of its overload set: the converter
// writes no `this->` there, as a static member function has no object, also where the name's first declaration is a
// non-static overload (Unreal's FLogTemplate::FormatTo, static, calling FormatLocalizedTo, whose const member overload is
// declared first; FName's static IsValidXName calling another). It wrote `this->` by that first declaration: "codegen
// does not support a member used outside a method". A local class's member function in it has its object.
class Text
{
public:
  int format(int x) const
  {
    return format(base, x);
  }
  static int format(int b, int x);
  static int twice(int x);
  static int thrice(int x)
  {
    return format(0, x) * 3;
  }
  static int counted(int x)
  {
    struct Counter
    {
      int count = 0;
      int bump()
      {
        return ++count;
      }
    };
    Counter counter;
    counter.bump();
    return format(0, x) + counter.bump();
  }
  template <class T>
  static T doubled(T x);
  template <class T>
  static T scaled(T x);

private:
  int base = 10;
};

int Text::format(int b, int x)
{
  return b * 100 + x;
}

int Text::twice(int x)
{
  return format(0, x) * 2;
}

template <class T>
T Text::doubled(T x)
{
  return format(2, x) * 2;
}

template <class T>
T Text::scaled(T x)
{
  auto apply = [](T y) { return format(1, y); };
  return apply(x);
}

int main()
{
  Text text;
  return text.format(5) == 1005 && Text::twice(3) == 6 && Text::thrice(2) == 6 && Text::scaled(4) == 104 &&
         Text::doubled(5) == 410 && Text::counted(7) == 9
           ? 0
           : 1;
}
