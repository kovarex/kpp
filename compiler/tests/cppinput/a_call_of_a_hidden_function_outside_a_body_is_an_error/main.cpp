#include "text.h"
int others();
int main()
{
  own::Word word{4};
  return lib::Sized<own::Word>(word).size == 4 && lib::Deep(word).depth == 6 && others() == 100 ? 0 : 1;
}
