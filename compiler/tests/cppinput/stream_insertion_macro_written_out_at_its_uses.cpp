// cppinput: an object-like macro that starts an insertion into a stream its namespace names (open-vcdiff's logging.h,
// `#define VCD_ERROR std::cerr << "ERROR: "`, used as `VCD_ERROR << "bad size " << size << VCD_ENDL;`) is written out
// at its uses, as the preprocessor did, where the converter kept it as a TODO comment and its uses named nothing
#include <iostream>

#define LOG_WARNING std::cerr << "WARNING: "
#define LOG_ERROR std::cerr << "ERROR: "

static int check(int size)
{
  if (size < 0)
  {
    LOG_ERROR << "negative size " << size << std::endl;
    return 1;
  }
  if (size > 100)
    LOG_WARNING << "large size " << size << std::endl;
  return 0;
}

int main()
{
  return check(-1) == 1 && check(300) == 0 && check(3) == 0 ? 0 : 1;
}
