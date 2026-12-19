// cppinput: an object-like macro of statements used as a statement with no `;` after it, among the statements of a
// function (Bullet's btDbvt.h: `#define DBVT_CHECKTYPE static const ICollide& typechecker = *(T*)1; (void)typechecker;`
// where its policies are templates, nothing elsewhere, used as `DBVT_CHECKTYPE` on a line of its own before
// `policy.Process(root);`; Blender's lineart_cpu.cc, `#define REMOVE_TRIANGLE_EDGE if (...) { ... } if (...) { ... }`
// before `return;`; its lineart_intern.hh, LRT_ITER_ALL_LINES_BEGIN, which opens a block and a loop that
// LRT_ITER_ALL_LINES_END closes), is written out where C++ reads it as statements, as the build has it there: the parse
// read its name as an expression or a declaration and lost at the statement after it (14 parse errors in btDbvt.h, each
// leaving its function unconverted: a switch's `break;`s were kept), and the declarations after them in the namespace
// were no longer read in it (a static function was not written private).
#define USE_TEMPLATE 0

#if USE_TEMPLATE
#define CHECK_TYPE \
  static const Policy &checked = *(T *)1; \
  (void)checked;
#else
#define CHECK_TYPE
#endif

#define CLEAR_MARKS \
  if (marks[0]) { \
    marks[0] = 0; \
  } \
  if (marks[1]) { \
    marks[1] = 0; \
  }

#define ITERATE_BEGIN \
  { \
    int seen = 0; \
    for (int k = 0; k < count; k++) { \
      seen++;
#define ITERATE_END \
  } \
  total += seen; \
  }

struct Policy {
  int sum = 0;
  void process(int value) { sum += value; }
};

namespace dbvt {

static void enumerate(int root, Policy &policy)
{
  CHECK_TYPE
  policy.process(root);
  if (root > 1) {
    enumerate(root - 1, policy);
  }
}

static int clear(int *marks)
{
  marks[2] = 5;
  CLEAR_MARKS
  return marks[0] + marks[1] + marks[2];
}

static int iterate(int count)
{
  int total = 0;
  ITERATE_BEGIN
  {
    total += k;
  }
  ITERATE_END
  return total;
}

static int after() { return 7; }

}  // namespace dbvt

int main()
{
  Policy policy;
  dbvt::enumerate(3, policy);
  int marks[3] = {1, 1, 0};
  return policy.sum == 6 && dbvt::clear(marks) == 5 && dbvt::iterate(4) == 10 && dbvt::after() == 7 ? 0 : 1;
}
