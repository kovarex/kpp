// cppinput: an object-like macro that its file defines again with another text, one of them outside a function's body,
// has the text of the definition that holds at each use, where it is written out: a constant of each definition would
// be another declaration of its name (Cycles' bvh.h, whose BVH_FUNCTION_NAME names each traversal function that
// shadow_all.h and traversal.h define in it, 12 texts; Blender's list sort, SORT_IMPL_FUNC), and a function's own
// constant would hide its text from the code after the function (LIMIT, which limit_after() read as 4, silently). Texts
// each in a function's body of its own are that function's constants (PRIME, as bmesh_region_match.cc's
// PRIME_VERT_SMALL, and the header's STEP in two methods); one whose other definition the configuration drops is a
// constant. A macro whose text names such a macro is written out too, with the other's text at each use the one that
// holds there, as the preprocessor rescans it (AREA, AREA_PLUS, AREA_WITH, the header's SQUARE, and HEADING
// `"title " TITLE`, whose literals are not joined where it is defined): a constant, or one joined literal, would have
// one of the other's texts at every use.
#include "layers.h"

#define SORT_FUNC sort_ints
static int SORT_FUNC(int x) { return x + 1; }
#undef SORT_FUNC

#define SORT_FUNC sort_ints_reversed
static int SORT_FUNC(int x) { return x + 2; }
#undef SORT_FUNC

#if 0
#  define SLOTS 8
#else
#  define SLOTS 4
#endif

namespace ccl {

int node_intersect(int a) { return a * 2; }
int aligned_node_intersect(int a) { return a * 3; }

#define NODE_INTERSECT node_intersect
#define FEATURES 1
int first() { return NODE_INTERSECT(FEATURES); }
#undef NODE_INTERSECT
#undef FEATURES

#define NODE_INTERSECT aligned_node_intersect
#define FEATURES 4
int second() { return NODE_INTERSECT(FEATURES); }
#undef NODE_INTERSECT
#undef FEATURES

}  // namespace ccl

#define WIDTH 4
#define AREA (WIDTH * 2)
#define AREA_PLUS (AREA + 1)
#define AREA_WITH(x) (AREA + (x))
#define TITLE "a"
#define HEADING "title " TITLE
static int area_first() { return AREA + AREA_PLUS + AREA_WITH(1); }
static const char* heading_first() { return HEADING; }
#undef WIDTH
#define WIDTH 5
#undef TITLE
#define TITLE "b"
static int area_second() { return AREA + AREA_PLUS + AREA_WITH(1); }
static const char* heading_second() { return HEADING; }

int layer_base() { return 10; }
int layer_top() { return 20; }

#define LIMIT 4
static int first_limit() { return LIMIT; }

static int resized_limit()
{
#undef LIMIT
#define LIMIT 8
  return LIMIT;
}

static int limit_after() { return LIMIT; }

static int vertex_hash(int v)
{
#define PRIME 7
  return v * PRIME;
#undef PRIME
}

static int face_hash(int f)
{
#define PRIME 11
  return f * PRIME;
#undef PRIME
}

int main()
{
  bool sorts = sort_ints(1) == 2 && sort_ints_reversed(1) == 3;
  bool nodes = ccl::first() == 2 && ccl::second() == 12;
  bool layers = LAYER_NAME() == 20 && LAYER_COUNT == 3 && layer_base() == 10;
  bool limits = first_limit() == 4 && resized_limit() == 8 && limit_after() == 8;
  bool hashes = vertex_hash(2) == 14 && face_hash(2) == 22 && Layer{5}.scaled() == 10 && Layer{5}.shifted() == 8;
  bool areas = area_first() == 8 + 9 + 9 && area_second() == 10 + 11 + 11 && small_square() == 4 && SQUARE == 9;
  bool headings = heading_first()[6] == 'a' && heading_second()[6] == 'b';
  return sorts && nodes && layers && limits && hashes && areas && headings && SLOTS == 4 ? 0 : 1;
}
