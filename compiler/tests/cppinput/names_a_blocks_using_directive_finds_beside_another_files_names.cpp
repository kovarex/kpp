// A name that a using-directive in a function's block finds is written with the namespace in which the translation unit finds
// it, `sound::volume`, where kpp, which sees every file's names, finds another file's beside it: front.cpp's, through the block's
// second directive. A call whose arguments may bring another function in, and one of the functions of several namespaces, stays
// bare below using-declarations of those that C++ has there. Until 2026-12-29 the names were left as written: a variable, a type and
// a function that takes the arguments alike were errors, and front's function was called where it took them better (Scaled(2)
// of an int, 502 for 104), without a word. Beside Unreal's MetasoundSource.cpp.
#include "horn.h"
#include "sound.h"

#define SOUND_VOLUME (volume + 0)

struct Own
{
  int v = 0;
};
int Weigh(Own)
{
  return 5;
}

int Values()
{
  using namespace sound;
  using namespace front;
  int cells[LIMIT] = {};
  return volume * 1000 + int(sizeof(cells) / sizeof(cells[0])) * 10 + SOUND_VOLUME;
}

int Types()
{
  using namespace sound;
  using namespace front;
  using enum Level;
  Range range;
  const Box<int> box{4};
  return range.to + Range{1}.to * 10 + box.size() * 100 + int(DEEP) * 1000 + int(Level::LOW) * 10000;
}

int Calls()
{
  using namespace sound;
  using namespace front;
  int (*scaled)(double) = &Scaled;
  return Scaled(2) + Half<int>(8) + scaled(1);
}

int Several()
{
  using namespace sound;
  using namespace horn;
  using namespace front;
  return Weigh(Own()) * 100 + Weigh(3) + Weigh(2.5);
}

namespace app {
struct Reader
{
  int Read() const
  {
    using namespace sound;
    using namespace front;
    return volume + Scaled(1);
  }
};
}  // namespace app

int main()
{
  if (Values() != 7207 || Types() != 34419 || Calls() != 211 || Several() != 516)
    return 1;
  return app::Reader().Read() == 109 && front::Known() == 1513 ? 0 : 2;
}
