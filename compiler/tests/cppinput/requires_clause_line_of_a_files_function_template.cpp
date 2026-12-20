// cppinput: a function template of its file (static) whose requires clause stands on a line of its own between the
// template header and the declaration is written with `private` before the header, not after the clause, also with a
// blank line after the clause (Unreal's StructuredLog.cpp, BasicLogV, where UE_AUTORTFM_ALWAYS_OPEN leaves one). Until
// 2026-12-20 it went after the clause, a parse error.
template <typename T>
concept Small = sizeof(T) <= 4;

template <typename T>
  requires Small<T>
static int twice(T x)
{
  return x * 2;
}

template <typename T>
  requires Small<T>

static int thrice(T x)
{
  return x * 3;
}

int main()
{
  return twice(3) + thrice(2) - 12;
}
