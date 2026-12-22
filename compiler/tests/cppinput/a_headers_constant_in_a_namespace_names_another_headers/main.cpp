#include "interface.h"
#include <cstring>
namespace app::editor {
static bool same(const char* a, const char* b) { return strcmp(a, b) == 0; }
static float toolbar() { return COLUMN + MARGIN; }
static unsigned int ids() { return ALL_IDS; }
}
int main()
{
  if (!app::editor::same(SEPARATOR, "--"))
    return 1;
  if (app::editor::toolbar() != 72.0f || app::ui::width() != 72.0f)
    return 2;
  return app::editor::ids() == 0xffffffffu ? 0 : 3;
}
