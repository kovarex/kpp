#pragma once

// A class whose functions a macro makes virtual, nested in another as Bullet's btDbvt::ICollide is, the macros undefined
// at the header's end, as btDbvt.h's DBVT_VIRTUAL is: a class of another file that derives from it overrides them.
#define TREE_VIRTUAL_DTOR(a) \
  virtual ~a() {}
#define TREE_VIRTUAL virtual

struct Tree {
  struct Collide {
    TREE_VIRTUAL_DTOR(Collide)
    TREE_VIRTUAL void Process(int) {}
    TREE_VIRTUAL bool Descent(int) { return true; }
  };
  int walk(Collide& collide) const {
    int visited = 0;
    for (int n = 0; n < 5; ++n)
      if (collide.Descent(n)) {
        collide.Process(n);
        ++visited;
      }
    return visited;
  }
};

#undef TREE_VIRTUAL_DTOR
#undef TREE_VIRTUAL
