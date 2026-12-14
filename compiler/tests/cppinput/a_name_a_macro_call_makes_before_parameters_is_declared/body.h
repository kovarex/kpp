// A traversal its includer names (FUNCTION_NAME) and makes (EXTRA), written in place at each #include
// (in-place-includes.txt), as Cycles' bvh/traversal.h.
inline int FULL_NAME(BVH)(int t)
{
  int hit = 0;
  switch (t & 3) {
    case 1: {
      hit = 2 * t + EXTRA;
      break;
    }
    default: {
      hit = 0;
      break;
    }
  }
  return hit;
}

inline int FUNCTION_NAME(int t) { return FULL_NAME(BVH)(t); }

#undef FUNCTION_NAME
#undef EXTRA
