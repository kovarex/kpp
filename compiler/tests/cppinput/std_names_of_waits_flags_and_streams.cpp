// cppinput: standard library names that kpp has under its own: std::atomic_flag with ATOMIC_FLAG_INIT,
// std::condition_variable_any, std::is_eq and the five beside it, std::iterator as an iterator class's base,
// std::istream_iterator and std::ostream_iterator. They lost std:: and were names nothing declares (oneTBB,
// audaspace and abseil in Blender).
#include <algorithm>
#include <atomic>
#include <compare>
#include <condition_variable>
#include <iterator>
#include <mutex>
#include <sstream>
#include <vector>

static std::atomic_flag busy = ATOMIC_FLAG_INIT;

class Counter : public std::iterator<std::forward_iterator_tag, int>
{
public:
  explicit Counter(int at) : at(at) {}
  reference operator*() { return at; }

private:
  value_type at;
};

class Gate
{
public:
  void wait()
  {
    std::unique_lock<std::mutex> lock(mutex);
    opened.wait(lock, [this] { return open; });
  }

  void set()
  {
    {
      std::lock_guard<std::mutex> lock(mutex);
      open = true;
    }
    opened.notify_all();
  }

private:
  std::mutex mutex;
  std::condition_variable_any opened;
  bool open = false;
};

int main()
{
  if (busy.test_and_set())
    return 1;
  busy.clear();
  Gate gate;
  gate.set();
  gate.wait();
  std::istringstream in("3 4 5");
  std::vector<int> numbers{std::istream_iterator<int>(in), std::istream_iterator<int>()};
  std::ostringstream out;
  std::copy(numbers.begin(), numbers.end(), std::ostream_iterator<int>(out, ","));
  auto order = numbers[0] <=> numbers[1];
  if (std::is_eq(order) || !std::is_neq(order) || !std::is_lt(order) || !std::is_lteq(order) || std::is_gt(order) || std::is_gteq(order))
    return 2;
  return out.str() == "3,4,5," && *Counter(7) == 7 ? 0 : 3;
}
