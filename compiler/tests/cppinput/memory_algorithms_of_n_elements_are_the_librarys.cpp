// cppinput: the standard library's algorithms of uninitialized memory (std::destroy_n, std::uninitialized_copy_n,
// std::uninitialized_default_construct_n, std::uninitialized_value_construct_n, std::uninitialized_move_n,
// std::uninitialized_fill_n, std::uninitialized_fill), std::construct_at and std::destroy_at are the library's
// (std::destroyN, std::uninitializedCopyN, ...). Until 2026-12-07 the converter wrote them without std::, names declared
// nowhere: Blender's BLI_memory_utils.hh, whose destruct_n, default_construct_n and uninitialized_copy_n Blender's Array
// and Vector call (4,290 uses that kpp's check of Blender's conversion could not resolve), and its destroy_at of `this`
// (39 errors).
#include <cstdlib>
#include <memory>

struct Counted
{
  static int alive;
  int value = 7;

  Counted()
  {
    ++alive;
  }

  Counted(const Counted &other) : value(other.value)
  {
    ++alive;
  }

  ~Counted()
  {
    --alive;
  }
};

int Counted::alive = 0;

int main()
{
  Counted *items = static_cast<Counted *>(std::malloc(4 * sizeof(Counted)));
  Counted *copies = static_cast<Counted *>(std::malloc(4 * sizeof(Counted)));
  std::uninitialized_default_construct_n(items, 4);
  std::uninitialized_copy_n(items, 4, copies);
  bool built = Counted::alive == 8;
  std::destroy_n(items, 4);
  std::uninitialized_value_construct_n(items, 2);
  std::uninitialized_move_n(copies, 2, items + 2);
  bool moved = Counted::alive == 8;
  std::destroy_at(copies + 3);
  std::construct_at(copies + 3);
  copies[3].value = 9;
  std::destroy_n(items, 4);
  std::uninitialized_fill_n(items, 2, copies[3]);
  std::uninitialized_fill(items + 2, items + 4, copies[0]);
  int sum = items[0].value + items[1].value + items[2].value + items[3].value;
  std::destroy_n(items, 4);
  std::destroy_n(copies, 4);
  std::free(items);
  std::free(copies);
  return built && moved && sum == 9 + 9 + 7 + 7 && Counted::alive == 0 ? 0 : 1;
}
