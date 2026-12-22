// cppinput: a macro's argument that is a type, in a member function: the parser reads the use as a call, and `unsigned int`
// in it as a name with no part at all, which is no member of the class, and no `this->` is written before it
#define SIZE_OF_TYPE(type) int(sizeof(type))
#define SIZE_OF_BOTH(first, second) (sizeof(first) + sizeof(second))

struct Buffer
{
  int fields() const { return SIZE_OF_TYPE(unsigned int); }
  int pointers() const { return int(SIZE_OF_BOTH(const char*, unsigned long long) + sizeof(count)); }

  int count = 3;
};

int main()
{
  Buffer buffer;
  return buffer.fields() == 4 && buffer.pointers() == 20 && buffer.count == 3 ? 0 : 1;
}
