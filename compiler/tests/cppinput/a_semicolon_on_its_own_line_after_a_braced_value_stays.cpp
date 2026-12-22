// cppinput: a `;` alone on its line after a value in braces, with an empty line between them, ends the declaration and stays
// (Unreal's MetasoundMathNodes.cpp, whose text macros are written out so); one after a block or a statement is empty and goes
template<typename T> struct Text { int length = 3; T value = T(2); };
using Name = Text<char>;
#define TICK(x)
template<typename T>
const Name displayName()
{
  static const Name name =
    Name{}

    ;
  return name;
}
int other(int x)
{
  static const Text<int> name = 
    Text<int>{}
;
  TICK(x)
  ;
  if (x > 0)
  {
    ++x;
  }
  ;
  return x + name.length;
}
Text<long> made()
{
  return Text<long>{5}
  ;
}
int main()
{
  int (*twice)(int) = [](int x) -> int
  {
    return 2 * x;
  }
  ;
  return displayName<int>().length == 3 && other(1) == 5 && made().length == 5 && twice(2) == 4 ? 0 : 1;
}
