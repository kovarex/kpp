/* A statement macro in C's do/while form whose body is empty (opus's `#define OPUS_PRINT_INT(value) do{}while(0)`,
   where valgrind is not checked), used as the statement of an if, an else, a loop or a do: written `{}` there, and
   nothing after a statement, a brace or a label, so that the statement after it stays after it. A conversion without
   marks (harness.cmd's C libraries, these cases) dropped the use with its `;` wherever it stood, and the statement after
   it became the if's: opus_decoder.c's `if (OPUS_CHECK_ARRAY(pcm, n)) OPUS_PRINT_INT(n); st->last_packet_duration = n;`
   set the duration only when the check found an error, which it never does. */
#define CHECK(value) never(value)
#define PRINT(value) do{}while(0)
#define NOTHING(value) do { } while (0)
#define ADD(value) do { total += (value); } while (0)
#define ADD_TWICE(value) do { total += (value); total += (value); } while (0)

static int total = 0;

static int never(int value)
{
  return value < 0;
}

int main(void)
{
  int last = 0, count = 0, i = 0;
  if (CHECK(3)) PRINT(3);
  last = 3;
  if (last != 3)
    return 1;
  if (CHECK(4))
    PRINT(4);
  else
    NOTHING(4);
  last = 4;
  if (last != 4)
    return 2;
  for (i = 0; i < 3; i++)
    NOTHING(i);
  count++;
  if (count != 1)
    return 3;
  while (i-- > 0)
    PRINT(i);
  count++;
  if (count != 2)
    return 4;
  do
    NOTHING(count);
  while (++i < 5);
  if (i != 5)
    return 5;
  if (CHECK(5)) NOTHING(5); else NOTHING(6);
  {
    NOTHING(count);
    count++;
  }
  if (count != 3)
    return 6;
  count++; NOTHING(count); count++;
  if (count != 5)
    return 7;
  switch (count)
  {
  case 5:
    NOTHING(count);
    count = 10;
    break;
  default:
    count = 20;
    break;
  }
  if (count != 10)
    return 8;
  switch (count)
  {
  case 10:
    NOTHING(count);
  case 11:
    count += 1;
    break;
  default:
    count = 0;
    break;
  }
  if (count != 11)
    return 9;
  if (count == 11)
    goto done;
  count = 0;
done:
  NOTHING(count);
  if (count != 11)
    return 10;
  if (count == 11)
    if (count < 0)
      NOTHING(count);
    else
      count = 12;
  if (count != 12)
    return 11;
  if (count > 0) { count++; } NOTHING(count); count--;
  if (count == 12) ADD(1); else ADD(100);
  for (i = 0; i < 3; i++)
    ADD(i);
  if (count == 12)
    ADD_TWICE(5);
  total += 1000;
  if (total != 1014)
    return 12;
  return 0;
}
