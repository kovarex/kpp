// cppinput: a source file's anonymous namespace's class is private to its file, and its members defined out of its
// block are what their declarations say, not private themselves (design.md 15): a static data member (abseil's
// numbers.cc, gflags.cc) and a nested class. Until 2026-12-20 each was written private, which kpp refuses.
namespace {
class Counter {
public:
  void add();
  static int count;
  struct Step;
};
void Counter::add() { ++count; }
int Counter::count = 0;
struct Counter::Step { int size = 2; };
}
int main() { Counter counter; counter.add(); Counter::Step step; return Counter::count + step.size - 3; }
