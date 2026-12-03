/* A comparison whose right side shifts, written without spaces (opus's pitch.c `for (i=1;i<len>>1;i++)` and
   mdct.c `i<(N4+1)>>1`): kpp reads `name<...>` as a template-id, so `a < b >> c` is an error there (design.md
   22), and the converter writes the right side in parentheses. It did so only for a `<` with space before it,
   as C++ writes an operator and not a template-id's `<`; C has no template-ids. */
int main(void)
{
  int len = 9, n4 = 5, halves = 0, quarters = 0, i;
  for (i=1;i<len>>1;i++)
    halves++;
  for(i=0;i<(n4+1)>>1;i++)
    quarters++;
  return halves == 3 && quarters == 3 ? 0 : 1;
}
