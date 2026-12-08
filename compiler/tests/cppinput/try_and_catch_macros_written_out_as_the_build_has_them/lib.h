#pragma once

#include <stdexcept>

/* A library's exception macros, as json.hpp's: try and catch where the build has exceptions, if (true) and if (false)
 * where it has none. */
#if (defined(__cpp_exceptions) || defined(__EXCEPTIONS)) && !defined(LIB_NOEXCEPTION)
#define LIB_THROW(exception) throw exception
#define LIB_TRY try
#define LIB_CATCH(exception) catch (exception)
#else
#include <cstdlib>
#define LIB_THROW(exception) std::abort()
#define LIB_TRY if (true)
#define LIB_CATCH(exception) if (false)
#endif

namespace lib
{

class Numbers
{
  public:
    int at(int index) const
    {
        LIB_TRY
        {
            return checked(index);
        }
        LIB_CATCH (std::out_of_range&)
        {
            return -1;
        }
    }

  private:
    int checked(int index) const
    {
        if (index < 0 || index > 2)
            LIB_THROW(std::out_of_range("index"));
        return values[index];
    }

    int values[3] = {1, 2, 3};
};

}  // namespace lib
