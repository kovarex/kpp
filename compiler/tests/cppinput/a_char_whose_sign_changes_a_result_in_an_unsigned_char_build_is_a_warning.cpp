// A build with -funsigned-char (its predefines define __CHAR_UNSIGNED__, as Blender's): kpp's char is signed, so each
// place where a char of 128 to 255 gives another result is a warning at the char, and the conversion changes none.
static int weights[256];

static int digitValue(char c)
{
  if (c >= '0' && c <= '9')
    return c - '0';
  return -1;
}

static int weigh(const char* text)
{
  int sum = 0;
  for (const char* p = text; *p; ++p)
  {
    char c = *p;
    sum += weights[c];
    if (c < ' ')
      sum += 1;
    if (c == 'a' || c == '\xE9')
      sum += 2;
    sum += digitValue(c) > 0 ? 1 : 0;
  }
  return sum;
}

int main()
{
  weights['a'] = 3;
  return weigh("a1") == 6 ? 0 : 1;
}
