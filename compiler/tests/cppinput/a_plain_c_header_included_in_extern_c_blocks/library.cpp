/* (what the C library's own sources define) */
extern "C" int word_order(const char *left, const char *right)
{
  while (*left && *left == *right) {
    left++;
    right++;
  }
  return *left - *right;
}

extern "C" int word_measure(int length, float *r_measured)
{
  *r_measured = length * 5.0f;
  return length;
}
