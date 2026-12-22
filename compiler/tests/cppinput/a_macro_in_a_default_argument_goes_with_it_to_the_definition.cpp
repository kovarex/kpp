// cppinput: a default argument that a function's declaration gives, written at the definition, has its macros written out
// there, as in code: Blender's `int safety = BORDERPADDING`, `#define BORDERPADDING (U.border_width * UI_SCALE_FAC + 3.0f *
// UI_SCALE_FAC)`, was "'BORDERPADDING' is not declared". A macro that becomes a constant keeps its name.
#include <cstdio>

struct Settings
{
  int border = 3;
  int scale = 2;
};
static Settings settings;

#define SCALE settings.scale
#define PADDING (settings.border * SCALE + 4 * SCALE)
#define TWICE(x) ((x) * 2)
#define LIMIT 100

static int padded(int value, int padding = PADDING);
static int doubled(int value, int by = TWICE(settings.border), int limit = LIMIT);

int main()
{
  settings.border = 5;
  printf("%d %d\n", padded(1), doubled(1));
  return padded(1) == 19 && padded(1, 2) == 3 && doubled(1) == 11 && doubled(99, 2) == 100 ? 0 : 1;
}

static int padded(int value, int padding) { return value + padding; }
static int doubled(int value, int by, int limit) { return value + by < limit ? value + by : limit; }
