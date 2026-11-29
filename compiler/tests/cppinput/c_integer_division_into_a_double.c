/* An integer division converted to a floating type: vorbis's bitrate.c `bm->avgfloat=PACKETBLOBS/2;`, 15/2 into a
   double, which C divides as integers (7) and then converts. kpp refuses an integer division converted to a
   floating type ("it truncates first"), the error that finds C++'s `double ratio = a / b;`, so the conversion
   writes the conversion C makes, `(double)(PACKETBLOBS / 2)`, at an assignment, an initialization, a return and
   a call's argument. A division of constants that divides exactly truncates nothing and is left as it is. */
#define PACKETBLOBS 15

typedef struct
{
  double avgfloat;
} bitrate_manager_state;

static double ratio(int a, int b)
{
  return a / b;
}

static float twice(float x)
{
  return x * 2;
}

int main(void)
{
  bitrate_manager_state bm;
  float third = 10 / 3;
  double exact = 16 / 2;
  double whole = (PACKETBLOBS + 1) / 2;
  double truncated = (PACKETBLOBS + 2) / 2;
  bm.avgfloat = PACKETBLOBS / 2;
  if (bm.avgfloat != 7 || third != 3 || exact != 8 || whole != 8 || truncated != 8)
    return 1;
  if (ratio(7, 2) != 3 || twice(7 / 2) != 6)
    return 2;
  return 0;
}
