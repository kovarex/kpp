/* cppinput: a C file's own declarations of a scoped library's function and variable (a prototype, an extern
   declaration), written where it does not include the library's header, are the library's (--convert-library), as
   a forward declaration of its struct is: they go, and the uses are qualified. The library tabling,
   c_own_declarations_of_a_scoped_librarys_names.uses\tabling\: tabling_sum is its interface's, tabling_fill and
   tabling_table are its implementation's own names (stb_dxt's internals that the game's compressor calls, which
   stb_dxt's harness declares). The declarations were the file's own, with no definition: `tabling_fill is used,
   but no definition of it was found`. */
void tabling_fill(void);
int tabling_sum(const unsigned char* values, int count);
extern unsigned char tabling_table[16][2];

int main(void)
{
  unsigned char values[3] = {1, 2, 3};
  tabling_fill();
  if (tabling_table[15][1] != 30)
    return 1;
  return tabling_sum(values, 3) == 6 ? 0 : 2;
}
