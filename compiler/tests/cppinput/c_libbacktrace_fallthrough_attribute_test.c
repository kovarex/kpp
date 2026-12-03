/* clang's answer to libbacktrace's internal.h test of the fallthrough attribute by its plain name, which the C mode did
   not have: an error ("an #if tests __has_attribute(fallthrough), which nothing the conversion reads defines and the
   library's undefined.txt does not list"). libbacktrace's decompressors end the cases of their switches that run on
   into the next with ATTRIBUTE_FALLTHROUGH. */
#ifdef __has_attribute
#if __has_attribute(fallthrough)
#define ATTRIBUTE_FALLTHROUGH __attribute__((fallthrough))
#endif
#endif
#ifndef ATTRIBUTE_FALLTHROUGH
#define ATTRIBUTE_FALLTHROUGH
#endif

static int sum(int n)
{
  int total = 0;
  switch (n)
  {
    case 3:
      total += 3;
      ATTRIBUTE_FALLTHROUGH;
    case 2:
      total += 2;
      ATTRIBUTE_FALLTHROUGH;
    case 1:
      total += 1;
      break;
    default:
      break;
  }
  return total;
}

int main(void)
{
  return sum(3) == 6 && sum(2) == 3 && sum(1) == 1 && sum(0) == 0 ? 0 : 1;
}
