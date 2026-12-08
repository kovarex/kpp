/* For interop/c_glibc_assert_in_an_inline_function.kpp: inline functions that assert, as Python's headers have them
   (Py_SIZE, PyTuple_SET_ITEM) in a build without NDEBUG, and one after them that asserts nothing (_Py_IsImmortal,
   which Py_DECREF calls). glibc's assert in C with GCC's extensions is a statement expression. */
#include <assert.h>

struct kpp_spec_box
{
  int count;
  int items[4];
};

static inline int kpp_spec_box_item(const struct kpp_spec_box *box, int index)
{
  assert(index >= 0);
  assert(index < box->count && "an item of the box");
  return box->items[index];
}

static inline void kpp_spec_box_set(struct kpp_spec_box *box, int index, int value)
{
  assert(index >= 0 && index < box->count);
  box->items[index] = value;
}

static inline int kpp_spec_box_last(const struct kpp_spec_box *box)
{
  return kpp_spec_box_item(box, box->count - 1);
}
