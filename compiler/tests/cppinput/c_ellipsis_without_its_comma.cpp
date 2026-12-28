// C's ellipsis without its comma ([dcl.fct] 3): after a parameter's name, after a type, in a function's type, beside parameter packs.
#include <map>

int first(int count...) { return count; }
typedef int (*Handler)(const char *...);
using Callback = void(int...);
using Lookup = int(std::map<int, int>&...);

struct Sink
{
  int (*print)(const char*...) = nullptr;
  static int none(const char*...) { return 5; }
};

template<typename... Args>
int all(Args...) { return int(sizeof...(Args)); }
template<typename... Args>
int pointers(const Args*...) { return int(sizeof...(Args)); }
template<typename... Args>
int elements(std::map<int, Args>*...) { return int(sizeof...(Args)); }

template<typename T>
struct Of { static const int COUNT = -1; };
template<typename R, typename... Args>
struct Of<R(Args...)> { static const int COUNT = int(sizeof...(Args)); };
template<typename R, typename T>
struct Of<R(T...)> { static const int COUNT = 100; };

int main()
{
  Handler handler = &Sink::none;
  Sink sink;
  sink.print = handler;
  return first(2, 3, 4) + sink.print("", 1) + all(1, 2) + Of<int(int, int)>::COUNT + Of<Callback>::COUNT == 111 ? 0 : 1;
}
