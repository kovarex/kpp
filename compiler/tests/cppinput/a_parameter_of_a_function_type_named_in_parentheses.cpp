// cppinput: a parameter of a function type whose name stands in parentheses, the first (`int(work)(int value, int by)`) or a
// later one (Blender's `bool(cleanup_check_cb)(ImBuf *ibuf, void *userkey, void *userdata)`), and a pointer to an array that
// `__restrict` qualifies (its `uchar (*__restrict srgb)[4]`). The first and the last made the function a variable to the
// conversion's parse, "expected ')'", the other was "expected ')' after parameters".
#include <cstdio>

struct Buffer
{
  int size;
};

static int apply(int(work)(int value, int by), int value) { return work(value, 3); }
static int run(int(task)()) { return task(); }
static int kept(const Buffer *buffers, int count, bool(check)(const Buffer *buffer, void *user), void *user);

static int kept(const Buffer *buffers, int count, bool(check)(const Buffer *buffer, void *user), void *user)
{
  int found = 0;
  for (int i = 0; i < count; i++)
    found += check(&buffers[i], user);
  return found;
}
static void scaled(unsigned char (*__restrict to)[4],
                   const float (*__restrict from)[4],
                   const int size,
                   const float (*__restrict scale)[3])
{
  for (int i = 0; i < size; i++)
    for (int k = 0; k < 4; k++)
      to[i][k] = (unsigned char)(from[i][k] * scale[0][0]);
}

static int times(int value, int by) { return value * by; }
static int seven() { return 7; }
static bool larger(const Buffer *buffer, void *user) { return buffer->size > *static_cast<int *>(user); }

int main()
{
  unsigned char to[2][4];
  const float from[2][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  const float scale[3][3] = {{2, 0, 0}, {0, 2, 0}, {0, 0, 2}};
  scaled(to, from, 2, scale);
  const Buffer buffers[] = {{1}, {5}, {9}};
  int limit = 4;
  printf("%d %d %d %d %d\n", apply(times, 7), run(seven), kept(buffers, 3, larger, &limit), int(to[0][3]), int(to[1][0]));
  return 0;
}
