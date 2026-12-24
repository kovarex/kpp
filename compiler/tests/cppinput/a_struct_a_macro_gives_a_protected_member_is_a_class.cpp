// A struct whose members a macro's use gives an access label, protected or private (ThorVG's thorvg.h: `struct Saver
// final { ~Saver(); ... _TVG_DECLARE_PRIVATE_BASE(Saver); };`, its first macro's text `protected: A(const A&) =
// delete; ...`, which another macro's text calls): a class in kpp, which refuses such a label in a struct.
#define DECLARE_PRIVATE(A) \
protected: \
    A(const A&) = delete; \
    const A& operator=(const A&) = delete; \
    A()

#define DECLARE_PRIVATE_BASE(A) \
    DECLARE_PRIVATE(A); \
public: \
    int value

struct Saver final
{
  ~Saver() {}
  static Saver* gen() { return new Saver; }
  DECLARE_PRIVATE_BASE(Saver);
};

Saver::Saver() : value(7) {}

int main()
{
  Saver* saver = Saver::gen();
  int value = saver->value;
  delete saver;
  return value == 7 ? 0 : 1;
}
