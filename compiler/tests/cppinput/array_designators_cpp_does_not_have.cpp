// C99's array designators, `[N] = value`, which C++ does not have (clang reads them in C++ too, and the converter's parse
// reads them for C, cArrayDesignators): an error of the conversion, not braces written on with designators in them.
static const int squares[3] = { [0] = 0, [1] = 1, [2] = 4 };

int main()
{
  return squares[2] == 4 ? 0 : 1;
}
