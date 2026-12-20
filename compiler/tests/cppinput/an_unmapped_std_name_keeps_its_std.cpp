#include <atomic>
#include <cstring>

int made = 0;

// The program's own of the name: `atomic_signal_fence(order)`, the call without its `std::`, makes one of these.
struct atomic_signal_fence
{
  atomic_signal_fence(std::memory_order) { ++made; }
};

int main()
{
  std::atomic_signal_fence(std::memory_order_seq_cst);
  if (made != 0)
    return 1;
  // (a C name, which kpp's library declares as C's, global: clib/CString.kpp)
  if (std::strncmp("fence", "fence", 5) != 0)
    return 2;
  return 0;
}
