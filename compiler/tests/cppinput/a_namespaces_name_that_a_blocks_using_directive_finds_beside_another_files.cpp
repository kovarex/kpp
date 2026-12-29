// A namespace's name that a using-directive in a function's block finds is written as the translation unit finds it,
// `sound::variables::volume`, where kpp, which sees every file's namespaces, finds another beside it (the front::variables of
// front.cpp, through the second directive of Play) or before it (the app::variables of app.cpp, around app::Play). C++ sees
// neither here. Found in Unreal's MetasoundSource.cpp, whose console variables are in a namespace of a name that another file
// has in a namespace inside. Until 2026-12-29 the names were left as written: Read's was front's volume, 3, without a word, and
// Play's call was an error.
#include "sound.h"

namespace sound::variables {
int volume = 7;
struct Range {
  int from = 1, to = 9;
};
int Scaled(int by)
{
  return volume * by;
}
namespace deeper {
int volume = 70;
}
}  // namespace sound::variables

#define SOUND_VOLUME (variables::volume + 0)

int Read()
{
  using namespace sound;
  using namespace front;
  return variables::volume;
}

int Play()
{
  using namespace sound;
  using namespace front;
  variables::Range range;
  return variables::volume * 1000 + variables::Scaled(2) * 10 + range.to + (SOUND_VOLUME == 7 ? 0 : 50000);
}

int Deeper()
{
  using namespace sound;
  using namespace front;
  using namespace variables;
  namespace inner = variables::deeper;
  return deeper::volume + inner::volume + Scaled(1);
}

namespace app {
int Play()
{
  using namespace sound;
  return variables::volume + variables::Scaled(3);
}
int Outer()
{
  int sum = 0;
  {
    using namespace sound;
    sum += variables::volume;
  }
  return sum;
}
}  // namespace app

int main()
{
  if (Read() != 7 || Play() != 7149 || Deeper() != 147 || app::Play() != 28 || app::Outer() != 7)
    return 1;
  return front::Level() == 3 && app::Level() == 4 ? 0 : 2;
}
