// cppinput: the converting constructors and conversion operators that a macro's expansion declares in a class's body,
// and in a class it defines, convert implicitly, as the class's own unmarked ones do in C++: Blender's shader_tool
// writes each node's constructors with `#define NODE_COMMON(Type) ... Type(const Node &node) : Node(...) {}` in its
// struct (`struct Expr : Node { NODE_COMMON(Expr); };`, `Expr e = node;`), and DNA_DEFINE_CXX_METHODS(Mesh) a Mesh's
// from the dna::internal::ShallowDataConstRef<Mesh> that `Tex tex = dna::shallow_copy(...)` gives. Until 2026-12-14
// the conversion wrote such an expansion without `implicit`: "copy-initialising Expr from Node by its constructor, which
// converts only when marked implicit" (257 errors of kpp's check of Blender's conversion). The copy and move
// constructors stay as they are; an `explicit` one loses the word, and `explicit(false)` is `implicit(!false)`, as the
// class's own are (until 2026-12-14 kept: "constructors are explicit by default: remove `explicit`").
#include <cstdio>

struct Node
{
  int kind = 0;
  int type() const { return kind; }
};

#define NODE_COMMON(Type, K) \
  static constexpr int Value = K; \
  Type() = default; \
  Type(const Node &node) : Node(node.type() == K ? node : Node{}) {}

struct Expr : Node
{
  NODE_COMMON(Expr, 3);

  int twice() const { return type() * 2; }
};

template<typename T>
struct ShallowRef
{
  const T *pointer;
};

template<typename T> ShallowRef<T> shallow(const T &other) { return {&other}; }

#define DEFINE_METHODS(class_name) \
  class_name() = default; \
  /* Its copies are made only from a ShallowRef. */ \
  class_name(const class_name &other) = delete; \
  class_name(class_name &&other) noexcept = delete; \
  class_name &operator=(const class_name &other) = delete; \
  class_name(const ShallowRef<class_name> ref) : class_name() { copy_from(*ref.pointer); } \
  template<typename Scale> class_name(Scale scale, int offset = 0) : class_name() { total = int(scale) + offset; } \
  explicit class_name(const char *text) : class_name() { total = text[0] - '0'; } \
  operator int() const { return total; }

struct Tally
{
  DEFINE_METHODS(Tally)

  void copy_from(const Tally &other) { total = other.total; }
  int total = 0;
};

#define DECLARE_WRAPPER(Name, T) \
  struct Name \
  { \
    T value; \
    Name(T v) : value(v) {} \
    Name(const Name &other) : value(other.value + 1) {} \
    explicit(false) Name(const char *text) : value(text[0] - '0') {} \
  };

DECLARE_WRAPPER(Meters, int)

static int length(Meters m) { return m.value; }

static Expr asExpr(const Node &node)
{
  Expr e = node;
  return e;
}

int main()
{
  Node n;
  n.kind = 3;
  Expr e = asExpr(n);
  if (e.twice() != 6 || Expr::Value != 3)
    return 1;
  Tally a;
  a.total = 5;
  Tally b = shallow(a);
  Tally c = 2.5;
  Tally d("7");
  int total = b;
  if (total != 5 || int(c) != 2 || int(d) != 7)
    return 2;
  Meters m = 7;
  Meters q = "4";
  if (length(m) != 8 || length(q) != 5)
    return 3;
  printf("%d %d %d %d %d\n", total, int(c), int(d), length(m), length(q));
  return 0;
}
