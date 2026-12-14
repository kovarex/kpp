// cppinput: what a switch body declares before its first label (`switch (ty) { using enum Kind; case Motion: ...}`,
// Blender's GHOST_SystemWayland) is in scope through the body, in kpp as in C++, and runs nothing: no `fallthrough;`
// follows it. Until 2026-12-14 one did, and kpp's check ended the head's names at the first label ("'Motion' is not
// declared"), or took a name declared outside the switch too (`describe(Scroll)` called describe(int) with 1).
enum class Kind { Motion, Scroll, Button };

const int Scroll = 7;

int describe(int n) { return n * 10; }
int describe(Kind k) { return int(k) + 1000; }

int weight(Kind k)
{
  switch (k) {
    using enum Kind;
    using Weight = long long;
    case Motion:
      return describe(Scroll);
    case Scroll:
      return int(Weight(Button) * 3);
    case Button:
      break;
  }
  return 40;
}

int main()
{
  if (weight(Kind::Motion) != 1001 || weight(Kind::Scroll) != 6 || weight(Kind::Button) != 40 || Scroll != 7)
    return 1;
  return 0;
}
