/* An object-like macro whose body is a signed number, used after a number (curl's parsedate.c: `#define tDAYZONE -60`,
   its table's `{"BST", 0 tDAYZONE}`), which C reads as a subtraction or an addition, 0 - 60: the body written there,
   where the name alone did not parse. Elsewhere the macro is the constant it is. */
#define DAYLIGHT -60
#define LATER +15

struct zone
{
  const char *name;
  int offset;
};

static const struct zone zones[] = {
  {"GMT", 0},
  {"BST", 0 DAYLIGHT},
  {"EDT", 300 DAYLIGHT},
  {"MEST", -60 DAYLIGHT},
  {"LATE", 10 LATER},
};

int main(void)
{
  int shift = DAYLIGHT;
  if (zones[1].offset != -60 || zones[2].offset != 240 || zones[3].offset != -120 || zones[4].offset != 25)
    return 1;
  if (shift != -60 || LATER != 15)
    return 2;
  return 0;
}
