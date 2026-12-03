/* OP_NAME(a, b): b, and a added to it (OP_KIND 1) or taken from it (OP_KIND 2), for the includer's OP_NAME and OP_KIND. */
#if OP_KIND == 1
#define OP_APPLY(a, b) ((b) + (a))
#elif OP_KIND == 2
#define OP_APPLY(a, b) ((b) - (a))
#endif
static int OP_NAME(int a, int b)
{
  int total = OP_APPLY(a, b);
  return total;
}
#undef OP_APPLY
#undef OP_NAME
#undef OP_KIND
