// cppinput: a class with several attribute macros between its keyword and its name (abseil's `class ABSL_LOCKABLE
// ABSL_ATTRIBUTE_WARN_UNUSED SpinLock {`) is read as one with one is: its members are its own. The second macro was
// taken for the class's name, its body was not read ("unexpected keyword in expression (at 'public')"), and its static
// members became `private`, as a file's own are.
#define LOCKABLE __attribute__((lockable))
#define WARN_UNUSED [[gnu::warn_unused]]
#define EXPORTED

class LOCKABLE WARN_UNUSED Lock
{
public:
  constexpr Lock() : word(0) {}
  static constexpr unsigned kHeld = 1;
  static constexpr bool isHeld(unsigned w) { return (w & kHeld) != 0; }
  bool take() { bool free = !isHeld(word); word |= kHeld; ++taken; return free; }
  static int taken;

private:
  unsigned word;
};
int Lock::taken = 0;

struct EXPORTED LOCKABLE EXPORTED Base
{
  static int made() { static int count = 0; return ++count; }
  int id = made();
};

// `final` and bases after the name, and a class whose macro is followed by no other.
class EXPORTED WARN_UNUSED Derived final : public Base
{
public:
  static const int kOffset = 10;
  int offset() const { return id + kOffset; }
};

struct EXPORTED Plain { static const int value = 7; };

int main()
{
  Lock lock;
  if (!lock.take() || lock.take() || Lock::taken != 2)
    return 1;
  Base base;
  Derived derived;
  if (base.id != 1 || derived.offset() != 12)
    return 2;
  return Plain::value == 7 ? 0 : 3;
}
