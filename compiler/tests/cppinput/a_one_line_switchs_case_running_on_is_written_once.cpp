// cppinput: a switch written on one line, a case of it running on into the next: the `fallthrough;` that kpp needs goes
// on that line, before the next label. Until 2026-12-20 it was written on a line of its own followed by everything
// before the label on its line, as if that were the label's indent: the switch's line written twice (Unreal's
// XFERTEXT, ScriptSerialization.inl, expanded into function bodies), its statements running twice where the copy parsed.
int calls[10];
void g(int n) { ++calls[n]; }
void clear() { for (int& c : calls) c = 0; }

void wholeFunction(int x) { g(0); switch (x) { case 0: break; case 1: g(1); case 2: g(2); g(3); break; default: g(9); break; } }

int oneLineSwitch(int x)
{
  g(0);
  switch (x) { case 1: g(1); case 2: g(2); break; case 3: g(3); break; }
  return calls[0];
}

void twoSwitches(int x, int y) { switch (x) { case 1: g(1); case 2: g(2); } switch (y) { case 1: g(3); case 2: g(4); } }

void nested(int x, int y)
{
  switch (x)
  {
    case 1:
      switch (y) { case 1: g(1); case 2: g(2); break; }
      g(3);
    case 2:
      g(4);
      break;
  }
}

void intoDefault(int x) { switch (x) { case 1: g(1); default: g(2); } }

void labelsOnOneLine(int x)
{
  switch (x)
  {
    case 1:
      g(1); case 2: g(2);
      break;
    case 3: case 4: g(3); case 5: g(4); break;
  }
}

#define DISPATCH(v) switch (v) { case 1: g(1); case 2: g(2); break; default: g(3); }

void fromMacro(int x) { DISPATCH(x) }

void severalLines(int x)
{
  switch (x)
  {
    case 1:
      g(1);
    case 2:
      g(2);
      break;
  }
}

bool is(int a, int b, int c, int d, int e)
{
  bool same = calls[0] == a && calls[1] == b && calls[2] == c && calls[3] == d && calls[4] == e;
  clear();
  return same;
}

int main()
{
  wholeFunction(1);
  if (!is(1, 1, 1, 1, 0))
    return 1;
  oneLineSwitch(1);
  if (!is(1, 1, 1, 0, 0))
    return 2;
  twoSwitches(1, 1);
  if (!is(0, 1, 1, 1, 1))
    return 3;
  nested(1, 1);
  if (!is(0, 1, 1, 1, 1))
    return 4;
  intoDefault(1);
  if (!is(0, 1, 1, 0, 0))
    return 5;
  labelsOnOneLine(1);
  labelsOnOneLine(4);
  if (!is(0, 1, 1, 1, 1))
    return 6;
  fromMacro(1);
  if (!is(0, 1, 1, 0, 0))
    return 7;
  severalLines(1);
  if (!is(0, 1, 1, 0, 0))
    return 8;
  return 0;
}
