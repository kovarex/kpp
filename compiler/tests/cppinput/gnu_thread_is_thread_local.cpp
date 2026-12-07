// cppinput: GCC's `__thread` is thread_local, as a static member's declaration and definition and a namespace's
// variable (Unreal's UnixPlatformTLS.h: `static __thread uint32 ThreadIdTLS;` and its definition `__thread uint32
// FUnixTLS::ThreadIdTLS = 0;`), where it was read as a type's name ("expected ';' after declaration")
#include <thread>

struct Tls
{
  static __thread int threadId;
};

__thread int Tls::threadId = 0;
static __thread int counter = 5;

int main()
{
  Tls::threadId = 7;
  counter += Tls::threadId;
  int seen = -1;
  std::thread other([&seen]() { seen = Tls::threadId + counter; });
  other.join();
  return counter == 12 && seen == 5 ? 0 : 1;
}
