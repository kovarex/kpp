// cppinput: a data member named in sizeof in a static member function, which has no object: the name stays as it is, as in code outside sizeof, and never `this->`, an error there. (Unreal's StreamedAudioChunkSeekTable.cpp: `static const int32 SizeOfHeader = sizeof(StartTimeOffset) + sizeof(AudioFramesPerEntry);`; until 2026-12-22 `sizeof(this->StartTimeOffset)`)
#include <cstdint>

class Table
{
public:
  uint32_t start = 1;
  uint16_t frames = 2;
  uint16_t cells[3] = {1, 2, 3};
  static int calcSize(int entries)
  {
    static const int header = sizeof(start) + sizeof(frames);
    return header + entries * int(sizeof(cells[0])) + int(sizeof(cells));
  }
  static int outside();
  int own() const { return int(sizeof(cells) / sizeof(cells[0])) + int(start) + frames; }
};

int Table::outside() { return int(sizeof(cells[1]) + sizeof(start)); }

int main()
{
  Table table;
  return Table::calcSize(2) == 16 && Table::outside() == 6 && table.own() == 6 ? 0 : 1;
}
