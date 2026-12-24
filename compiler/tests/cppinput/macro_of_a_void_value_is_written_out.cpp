// A macro whose text is a value of type void (`(void)0`, in parentheses or not, `static_cast<void>(0)`) is written out at
// its uses: no constant is of that type. (OpenImageIO's `#define OIIO_ABORT_IF_DEBUG (void)0`, the last operand of its
// assertions' comma expression: until 2026-12-22 `const auto OIIO_ABORT_IF_DEBUG = (void)0;`, which is an error.)
#define NOTHING ((void)0)
#define NOTHING_BARE (void)0
#define NOTHING_CAST static_cast<void>(0)
#define COUNTED(count, x) ((x) ? NOTHING : (++count, NOTHING_BARE))
#define ZERO (0)

int main()
{
  int failed = ZERO;
  COUNTED(failed, failed == 0);
  COUNTED(failed, failed == 1);
  if (failed == 2)
    NOTHING;
  else
    NOTHING_CAST;
  failed > 0 ? NOTHING : NOTHING_BARE;
  return failed - 1;
}
