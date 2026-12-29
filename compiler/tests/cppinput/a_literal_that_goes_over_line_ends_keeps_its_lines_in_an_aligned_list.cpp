// cppinput: a line that starts within a string literal, one that a `\` at the end of the line before continues, is the
// literal's text: it stays as written where the lines of a list move with what stands before the list. `static` is a
// letter shorter than kpp's `private`, and "to\" that goes on with "gether" was "to gether", without a word.
// found by a C program written to compare what the conversion keeps of string literals
static const char *names[] = {"to\
gether", "a\
  b",
                              "c"};

static bool same(const char *a, const char *b)
{
  for (; *a && *a == *b; ++a)
    ++b;
  return *a == *b;
}

static bool all(bool first, bool second, bool third) { return first && second && third; }

int main()
{
  if (!same(names[0], "together") || !same(names[1], "a  b") || !same(names[2], "c"))
    return 1;
  static const bool found = all(same("x\
y", "xy"), same("\
z", "z"),
                                same("w", "w"));
  return found ? 0 : 2;
}
