/* A floating constant in braces that initialize an integer: vorbis's psych_44.h writes `{99.},{{99.},{99.}}` for
   the int arrays of vorbis_info_psy_global. C converts the value; a kpp brace initializer does not narrow, so the
   conversion writes the conversion C makes, `(int)99.`, through nested braces, arrays and structs. An integer
   constant in a floating member's braces converts without one. */
typedef struct
{
  float thresh[2];
  int coupling_pkHz[3];
  int coupling_pointlimit[2][3];
  double scale;
} psy_global;

static const psy_global globals[2] = {
  {{20.f, 14.f}, {99.}, {{99.}, {-6.5, 3.9}}, 1},
  {{12.f, 10.f}, {0., 1, 2.}, {{0.}, {0.}}, 2.5},
};

int main(void)
{
  int local[2] = {2.5, -1.5};
  if (globals[0].coupling_pkHz[0] != 99 || globals[0].coupling_pkHz[1] != 0)
    return 1;
  if (globals[0].coupling_pointlimit[1][0] != -6 || globals[0].coupling_pointlimit[1][1] != 3)
    return 2;
  if (globals[1].coupling_pkHz[2] != 2 || globals[0].scale != 1 || globals[1].scale != 2.5)
    return 3;
  if (local[0] != 2 || local[1] != -1)
    return 4;
  return 0;
}
