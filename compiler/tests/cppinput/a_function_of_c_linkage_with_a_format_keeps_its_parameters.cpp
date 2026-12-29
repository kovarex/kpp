// cppinput: a function with a printf format and C's linkage keeps its parameters, as C's callers and definitions have
// them (until 2026-12-29 its declaration took a std::Text, which kpp passes to no C function)
extern "C" int printf(const char* format, ...);
extern "C" int note(int key, const char* format, ...);

extern "C" int note(int key, const char* format, ...)
{
  int length = 0;
  while (format[length] != 0)
    ++length;
  return key + length;
}

static int noted(int key, const char* format, ...)
{
  return key + (format[0] == 'n');
}

int main()
{
  printf("%d and %s\n", 5, "text");
  if (note(3, "value %d", 4) != 11)
    return 1;
  return noted(2, "n") == 3 ? 0 : 2;
}
