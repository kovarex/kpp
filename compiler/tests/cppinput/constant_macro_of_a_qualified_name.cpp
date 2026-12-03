// cppinput: an object-like macro whose body names a qualified name, here a pointer cast to a class's nested type
// (re2's dfa.cc, `#define DeadState reinterpret_cast<DFA::State*>(1)`: the special states that its DFA's member
// functions compare the next state with), is a constant, as one whose body names nothing qualified is. The converter
// took the `::` for text no value has and left the macro a TODO, each use a name nothing declares.
namespace engine {

class Machine {
 public:
  struct State {
    int id;
  };

  int Classify(State* s) const;
  State* Step(int input);
};

#define DeadState reinterpret_cast<Machine::State*>(1)
#define FullState reinterpret_cast<Machine::State*>(2)
#define SpecialMax FullState

int Machine::Classify(State* s) const {
  if (s == DeadState)
    return -1;
  if (s == FullState)
    return -2;
  if (s <= SpecialMax)
    return -3;
  return s->id;
}

Machine::State* Machine::Step(int input) {
  if (input < 0)
    return DeadState;
  if (input == 0)
    return FullState;
  return nullptr;
}

}  // namespace engine

int main() {
  engine::Machine machine;
  engine::Machine::State real{7};
  if (machine.Classify(machine.Step(-5)) != -1)
    return 1;
  if (machine.Classify(machine.Step(0)) != -2)
    return 2;
  if (machine.Classify(machine.Step(1)) != -3)
    return 3;
  if (machine.Classify(&real) != 7)
    return 4;
  return 0;
}
