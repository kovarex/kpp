// cppinput: a using-directive whose name starts with `::` is of the global namespace's, also in a namespace that has one of the
// same name (Unreal's RewindDebuggerEngineEditorBridge.cpp: `using namespace ::RewindDebugger;` in UE::RewindDebugger), and its
// names are written after `::` where kpp finds the inner one
namespace debugger
{
  struct Track { int length = 7; };
  inline int speed() { return 5; }
  namespace marks { inline int count() { return 3; } }
}
namespace engine
{
  namespace debugger
  {
    using namespace ::debugger;
    int own() { return 100; }
    int total(const Track& track) { return track.length * speed() + own(); }
  }
  namespace bridge
  {
    using namespace ::debugger;
    int marked() { return marks::count() + speed(); }
  }
  namespace views
  {
    using namespace debugger;
    int seen() { return own() + 1; }
  }
}
int inFunction()
{
  using namespace ::debugger;
  Track track;
  return track.length;
}
int main()
{
  debugger::Track track;
  if (engine::debugger::total(track) != 135)
    return 1;
  if (engine::bridge::marked() != 8)
    return 2;
  if (engine::views::seen() != 101)
    return 3;
  return inFunction() == 7 ? 0 : 4;
}
