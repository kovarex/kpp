// cppinput: where a using-directive's functions are one overload set with the global ones, private using-declarations name them for the whole file, but not where the file writes the name with the global namespace too, which has its own functions alone, `::pick(1.0f)`: the blocks of the bare uses have the using-declarations then
namespace lib
{
struct Item
{
  int v = 0;
};
inline int pick(float) { return 2; }
inline int pick(Item) { return 3; }
}
inline int pick(double) { return 1; }
using namespace lib;

template<typename T>
int chosen(T v)
{
  return pick(v);
}

int main()
{
  if (chosen(1.0f) != 2 || chosen(1.0) != 1 || chosen(Item()) != 3 || pick(2.0f) != 2)
    return 1;
  return ::pick(1.0f) == 1 && ::pick(1.0) == 1 ? 0 : 2;
}
