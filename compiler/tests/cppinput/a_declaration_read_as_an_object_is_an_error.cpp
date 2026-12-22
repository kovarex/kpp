// A statement that can be a declaration is one in C++: `Lock(mutex);` in a body declares a new variable mutex, which hides
// the parameter, and locks nothing; kpp makes a Lock of mutex and drops it (design.md 22). Each is an error of the
// conversion, at its line, never an object the C++ program did not make. What no declaration can be is converted.
namespace std { template <typename T> struct unique_lock { unique_lock() {} explicit unique_lock(T&) {} }; struct mutex {}; }
int made = 0;
struct Lock { int value; Lock() : value(0) {} Lock(int v) : value(v) { ++made; } int get() { return value; } Lock& operator+=(int n) { value += n; return *this; } };
typedef Lock Alias;

int plain(int mutex) { { Lock(mutex); } return mutex; }
int throughAlias(int mutex) { { Alias((mutex)); } return mutex; }
int initialized(int mutex) { { Lock(mutex) = 5; } return mutex; }
int ofAParameter(int mutex) { { Lock(mutex)(5); } return mutex; }
template <typename T> int ofATemplate(int mutex) { { T(mutex); } return mutex; }
int ofStd(std::mutex& mutex) { { std::unique_lock<std::mutex>(mutex); } return made; }

int notDeclarations(int mutex)
{
  Lock(mutex).get();
  Lock(mutex) += 2;
  (void)Lock(mutex);
  Lock(mutex + 1);
  Lock(5);
  Lock{mutex};
  return made;
}

int main() { std::mutex m; return plain(1) + throughAlias(1) + initialized(1) + ofAParameter(1) + ofATemplate<Lock>(1) + ofStd(m) + notDeclarations(1); }
