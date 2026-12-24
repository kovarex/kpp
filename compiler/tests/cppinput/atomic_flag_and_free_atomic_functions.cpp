// cppinput: std::atomic_flag is the library's AtomicFlag, ATOMIC_FLAG_INIT its clear state, and <atomic>'s free functions with a memory order (atomic_fetch_add_explicit ...) and atomic_compare_exchange_strong and _weak the library's, which take the order last
#include <atomic>
#include <cstdint>

class Spinlock
{
public:
  void Lock() { while (Flag.test_and_set(std::memory_order_acquire)) {} }
  void Unlock() { Flag.clear(std::memory_order_release); }

private:
  std::atomic_flag Flag = ATOMIC_FLAG_INIT;
};

template <typename T>
T AtomicMin(std::atomic<T>& v0, T const& v1)
{
  T initial, least;
  do
  {
    initial = v0;
    least = initial < v1 ? initial : v1;
  } while (!std::atomic_compare_exchange_strong(&v0, &initial, least));
  return initial;
}

class RefCounted
{
public:
  void IncRef() const { std::atomic_fetch_add_explicit(&Count, 1, std::memory_order_relaxed); }
  bool DecRef() const { return std::atomic_fetch_sub_explicit(&Count, 1, std::memory_order_acq_rel) == 1; }

private:
  mutable std::atomic<uint32_t> Count{0};
};

int main()
{
  Spinlock lock;
  lock.Lock();
  lock.Unlock();
  lock.Lock();

  std::atomic<int> least(7);
  if (AtomicMin(least, 9) != 7 || least != 7 || AtomicMin(least, 3) != 7 || least != 3)
    return 1;
  RefCounted counted;
  counted.IncRef();
  counted.IncRef();
  if (counted.DecRef() || !counted.DecRef())
    return 2;
  static std::atomic_flag once = ATOMIC_FLAG_INIT;
  if (once.test_and_set() || !once.test_and_set())
    return 3;
  bool expected = true;
  std::atomic<bool> done(false);
  if (std::atomic_compare_exchange_weak_explicit(&done, &expected, true, std::memory_order_acq_rel, std::memory_order_acquire) || expected)
    return 4;
  return std::atomic_load_explicit(&done, std::memory_order_acquire) || std::atomic_exchange_explicit(&least, 5, std::memory_order_relaxed) != 3 ? 5 : 0;
}
