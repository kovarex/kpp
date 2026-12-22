// cppinput: `new (T)`, a type in parentheses with no initializer after it, is a new of T, never a place (ControlRigProfiling.cpp's
// `FCounterTree* Child = new(FCounterTree);`); a placement new beside it stays one
#include <new>
struct Tree
{
  int seconds = 4;
  Tree* child = nullptr;
};
template<class T> struct Box { T value = T(3); };
int take(Tree* a, Box<int>* b) { int r = a->seconds + b->value; delete a; delete b; return r; }
int main()
{
  Tree* tree = new(Tree);
  tree->child = new (Tree);
  bool more = tree->seconds == 4;
  Tree* other = more ? new (Tree) : nullptr;
  int taken = take(new(Tree), new (Box<int>));
  alignas(Tree) char place[sizeof(Tree)];
  Tree* placed = new (place) Tree;
  Tree* again = new (place) Tree{6, nullptr};
  int result = tree->child->seconds + other->seconds + taken + again->seconds + (placed == again ? 1 : 0);
  delete other;
  delete tree->child;
  delete tree;
  return result == 4 + 4 + 7 + 6 + 1 ? 0 : 1;
}
