#pragma once

/* An access specifier that a macro gives, as json.hpp's JSON_PRIVATE_UNLESS_TESTED: public where the library's tests
 * build it, private otherwise. */
#ifdef LIB_TESTS_PRIVATE
#define LIB_PRIVATE_UNLESS_TESTED public
#else
#define LIB_PRIVATE_UNLESS_TESTED private
#endif

class Counter
{
  public:
    Counter(int start) : value(start) {}

    int next()
    {
        return ++value;
    }

  LIB_PRIVATE_UNLESS_TESTED:
    int value = 0;
};
