// cppinput: an object macro whose text calls a function-like macro (Blender's ASSERT_SOFT_HARD_LIMITS, which calls
// CLOG_ERROR) with an argument a macro expands (CONTAINER_RNA_ID(cont)) is written out at its use without the marks
// the converter keeps around such an argument while it renames (until 2026-12-07 they were written out with it, two
// control characters no lexer reads)
#include <cstdio>
#define STRINGIFY_APPEND(a, b) "" a #b
#define STRINGIFY(x) STRINGIFY_APPEND("", x)
struct Logger
{
  int level = 3;
};
int logged = 0;
void report(Logger *, int level, const char *where, const char *function, const char *format, const char *a, const char *b)
{
  logged = level + (where[0] != 0) + (function[0] != 0) + (format[0] == 'e') + (a[0] == 'n') + (b[0] == 'i');
}
#define CLOG_AT_LEVEL(ref, verbose_level, ...) \
  { \
    Logger *_l = (ref); \
    if (_l->level >= verbose_level) { \
      report(_l, verbose_level, __FILE__ ":" STRINGIFY(__LINE__), __func__, __VA_ARGS__); \
    } \
  } \
  ((void)0)
#define CLOG_ERROR(ref, ...) CLOG_AT_LEVEL(ref, 2, __VA_ARGS__)
struct Name
{
  const char *s;
  const char *c_str() const { return s; }
};
struct Container
{
  long long x;
};
#define CONTAINER_ID(cont) (((const Name *)(((Container *)(cont)) + 1))->c_str())
#define CHECK_LIMITS \
  if (lo < 0) { \
    CLOG_ERROR(&CLOGREF, "error: %s.%s", CONTAINER_ID(cont), identifier); \
  } \
  (void)0
Logger CLOGREF;
struct Both
{
  Container c;
  Name n;
};

int check(void *cont_, const char *identifier, int lo)
{
  Container *cont = static_cast<Container *>(cont_);
  CHECK_LIMITS;
  return logged;
}

int main()
{
  Both both{{1}, {"name"}};
  return check(&both, "id", -1) == 7 ? 0 : 1;
}
