// cppinput: a macro whose text calls a function-like macro that passes its argument on to another one is a constant of
// what the three write (until 2026-12-29 with the conversion's own marks around the argument in it, which kpp does not
// read)
#define MAJOR 3
#define VERSION_OF(major, minor) ((major) * 100 + (minor))
#define VERSION VERSION_OF(MAJOR, 2)
#define NEWER_THAN(major, minor) (VERSION > VERSION_OF(major, minor))
#define NEWER_THAN_MAJOR NEWER_THAN(MAJOR, 0)
#define NEWER_THAN_NEXT NEWER_THAN(MAJOR + 1, 0)

int main()
{
  return VERSION == 302 && NEWER_THAN_MAJOR && !NEWER_THAN_NEXT ? 0 : 1;
}
