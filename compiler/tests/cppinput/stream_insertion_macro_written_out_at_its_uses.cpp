// cppinput: an object-like macro that starts an insertion into a stream its namespace names (open-vcdiff's logging.h,
// `#define VCD_ERROR std::cerr << "ERROR: "`, used as `VCD_ERROR << "bad size " << size << VCD_ENDL;`) is written out
// at its uses, as the preprocessor did, where the converter kept it as a TODO comment and its uses named nothing; and
// another name for one (`#define VCD_DFATAL VCD_ERROR`) is written out as its text
#include <iostream>

#define REPORT_WARNING std::cerr << "WARNING: "
#define REPORT_ERROR std::cerr << "ERROR: "
#define REPORT_FATAL REPORT_ERROR

static int check(int size)
{
  if (size < 0)
  {
    REPORT_ERROR << "negative size " << size << std::endl;
    return 1;
  }
  if (size > 1000)
  {
    REPORT_FATAL << "size " << size << " past the limit" << std::endl;
    return 2;
  }
  if (size > 100)
    REPORT_WARNING << "large size " << size << std::endl;
  return 0;
}

int main()
{
  return check(-1) == 1 && check(300) == 0 && check(3) == 0 && check(2000) == 2 ? 0 : 1;
}
