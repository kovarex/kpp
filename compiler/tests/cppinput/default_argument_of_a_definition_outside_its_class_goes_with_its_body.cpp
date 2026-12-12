// A default argument that a member function's definition outside its class gives, where the class's declaration gives
// none ([dcl.fct.default] 6: it adds to the declaration's), is the declaration's where the body moves into the class
// (Blender's BLI_string_ref.hh declares `StringRef substr(int64_t start, int64_t size) const;` in StringRefBase and
// defines it below the class as `StringRefBase::substr(const int64_t start, const int64_t max_size = INT64_MAX)`). It
// went with the definition's head, and every call of one argument was refused (46 in Blender's conversion).
#include <cstdint>

struct Text {
  const char *data;
  int64_t size;

  Text part(int64_t start, int64_t count) const;
  int64_t find(char c, int64_t from) const;
};

Text Text::part(const int64_t start, const int64_t count = INT64_MAX) const
{
  const int64_t rest = size - start;
  return Text{data + start, count < rest ? count : rest};
}

int64_t Text::find(char c, int64_t from = 0) const
{
  for (int64_t i = from; i < size; i++) {
    if (data[i] == c) {
      return i;
    }
  }
  return -1;
}

int main()
{
  const Text text{"hello world", 11};
  const Text world = text.part(6);
  return world.size == 5 && text.find('o') == 4 && text.find('o', 5) == 7 && text.part(0, 4).size == 4 ? 0 : 1;
}
