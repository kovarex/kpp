#pragma once

#include <cstddef>

/* A macro of a template's head and one of the type it is the head of, as json.hpp's NLOHMANN_BASIC_JSON_TPL_DECLARATION
 * and NLOHMANN_BASIC_JSON_TPL before the functions of a basic_json. */
#define LIB_ARRAY_TEMPLATE template<typename ValueType, int Size>
#define LIB_ARRAY Array<ValueType, Size>

namespace lib
{

template<typename ValueType, int Size>
class Array
{
  public:
    ValueType values[Size] = {};
};

LIB_ARRAY_TEMPLATE
std::size_t size(const LIB_ARRAY&)
{
    return Size;
}

}  // namespace lib
