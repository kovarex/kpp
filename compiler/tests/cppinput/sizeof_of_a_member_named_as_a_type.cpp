// A data member that sizeof's operand names alone or under subscripts, which the parser reads as a type (an array of
// it), is named through this as in code: imgui_draw.cpp's `memset(&_Channels[0], 0, sizeof(_Channels[0]))`, with
// _Channels an ImVector, stayed bare, which kpp read as an array type too, and its code generator had no size for
// the element of a class's operator[]. The subscripts' indexes are code (`sizeof(rows[count - 1])`).
#include <stddef.h>

static void zero(void* p, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    ((char*)p)[i] = 0;
}

template<typename T>
struct List
{
  T* Data;
  int Size;
  T& operator[](int i) { return Data[i]; }
};

struct Channel
{
  int commands;
  long long indexes;
};

class DrawList
{
public:
  DrawList() : count(2) { channels.Data = storage; channels.Size = 2; }
  int sizes() const;
  void clear()
  {
    zero(&channels[0], sizeof(channels[0]));
    zero(rows, sizeof(rows));
  }

  List<Channel> channels;
  Channel storage[2];
  short rows[3][4];
  int count;
};

int DrawList::sizes() const
{
  return (int)(sizeof(storage) + sizeof(storage[0]) + sizeof(rows[count - 1]) + sizeof(rows[0][1]));
}

int main()
{
  DrawList list;
  list.storage[0].commands = 5;
  list.rows[1][2] = 7;
  list.clear();
  if (list.storage[0].commands != 0 || list.rows[1][2] != 0)
    return 1;
  return list.sizes() == 32 + 16 + 8 + 2 ? 0 : 2;
}
