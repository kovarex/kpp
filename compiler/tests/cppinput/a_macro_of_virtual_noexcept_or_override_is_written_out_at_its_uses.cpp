// A macro whose text is a word a declaration takes, `virtual`, `noexcept`, `override`, `final` or `mutable` (Bullet's
// btDbvt.h `#define DBVT_VIRTUAL virtual` before ICollide's member functions, whose overrides do not say override, and
// btThreads.h's `#define BT_OVERRIDE override` with MSVC; audaspace's Exception.h `#define AUD_NOEXCEPT noexcept` after
// its exceptions' destructors and what()), is written out at its uses. A function such a macro makes virtual is virtual
// to the conversion too: its overrides say override, and a struct that declares one, or derives from one that does, is a
// class, also where the class is another file's whose macro is undefined after it (collide.h, as btDbvt.h #undefs
// DBVT_VIRTUAL at its end). One whose macro says override, or final, says it once.
#include <exception>

#include "collide.h"

#ifdef _MSC_VER
#define SHAPES_NOEXCEPT
#else
#define SHAPES_NOEXCEPT noexcept
#endif

#if SHAPES_USE_TEMPLATE
#define SHAPES_VIRTUAL
#define SHAPES_VIRTUAL_DTOR(a)
#else
#define SHAPES_VIRTUAL virtual
#define SHAPES_VIRTUAL_DTOR(a) virtual ~a() {}
#endif

#define SHAPES_OVERRIDE override
#define SHAPES_FINAL final
#define SHAPES_MUTABLE mutable

struct Visitor {
  virtual ~Visitor() {}
  SHAPES_VIRTUAL int visit(int x) { return x; }
  SHAPES_VIRTUAL bool descend(int depth) { return depth < 2; }
};

struct Doubler : Visitor {
  int visit(int x) { return 2 * x; }
  bool descend(int) { return false; }
};

struct Tripler : Visitor {
  int visit(int x) SHAPES_OVERRIDE { return 3 * x; }
  bool descend(int) SHAPES_FINAL { return true; }
};

// (as Bullet's ICollide: no virtual function but by the macros)
struct Collider {
  SHAPES_VIRTUAL_DTOR(Collider)
  SHAPES_VIRTUAL bool hit(int x) { return x > 0; }
  SHAPES_VIRTUAL bool all(int) const {
    ++asked;
    return true;
  }
  SHAPES_MUTABLE int asked = 0;
};

struct Counter : Collider {
  int hits = 0;
  bool hit(int x) {
    ++hits;
    return x > 1;
  }
};

struct Summer : Tree::Collide {
  int sum = 0;
  void Process(int n) { sum += n; }
  bool Descent(int n) { return n < 3; }
};

class Failure : public std::exception {
public:
  ~Failure() SHAPES_NOEXCEPT override {}
  const char* what() const SHAPES_NOEXCEPT override { return "failure"; }
};

int run(Visitor& visitor, int value) { return visitor.descend(0) ? visitor.visit(value) : -visitor.visit(value); }

int collide(Collider& collider) { return collider.hit(1) + 2 * collider.hit(2) + 4 * collider.all(3); }

int main() {
  Doubler doubler;
  Tripler tripler;
  Visitor plain;
  Failure failure;
  const std::exception& thrown = failure;
  Counter counter;
  Collider collider;
  bool visited = run(doubler, 21) == -42 && run(tripler, 2) == 6 && run(plain, 5) == 5;
  bool collided = collide(counter) == 6 && counter.hits == 2 && counter.asked == 1 && collide(collider) == 7 && collider.asked == 1;
  Tree tree;
  Summer summer;
  bool walked = tree.walk(summer) == 3 && summer.sum == 3;
  return visited && collided && walked && thrown.what()[0] == 'f' ? 0 : 1;
}
