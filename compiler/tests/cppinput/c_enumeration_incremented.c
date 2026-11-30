/* An enumeration's value incremented or decremented, `x++` (C reads it `x = x + 1`, the int converted back to the
   enumeration as on assignment), where its value goes unused: a statement and a for's step. curl's easy.c and url.c
   step `for(i = (enum dupstring)0; i < STRING_LAST; i++)`, ftp.c its parameter `ftpport fcmd` in `fcmd++`, and http.c
   the anonymous enumeration of a struct's member, `http->sending++`. kpp, as C++, gives an enumeration no ++ ("a value
   of type int32 does not convert to the enumeration dupstring without a cast", 7 in curl): it is written as C reads it,
   `i = (step)(i + 1)`, the type named as the code names it, or decltype(...) where it has no name. */
enum step
{
  FIRST,
  SECOND,
  THIRD,
  LAST
};

typedef enum
{
  LOW,
  HIGH
} level;

struct sending
{
  enum
  {
    NOTHING,
    REQUEST,
    BODY
  } phase;
};

static int levels(level l)
{
  int count = 0;
  for (; l <= HIGH; l++)
    count++;
  return count;
}

int main(void)
{
  enum step s;
  int steps = 0, total = 0;
  struct sending http = {NOTHING};
  struct sending *h = &http;
  for (s = FIRST; s < LAST; s++, steps++)
    total += s;
  s--;
  --s;
  ++s;
  h->phase++;
  ++http.phase;
  return steps == 3 && total == 3 && s == THIRD && http.phase == BODY && levels(LOW) == 2 ? 0 : 1;
}
