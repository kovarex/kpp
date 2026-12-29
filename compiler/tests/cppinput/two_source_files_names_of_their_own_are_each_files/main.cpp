// C++ compiles a source file with the headers that it includes and with no other source file: what two of them declare for
// themselves under one name (in an unnamed namespace, `static`, a constant, an alias, a class that no header declares, what a
// using-directive or a using-declaration finds) is two things. The conversion took one file's for every file's, silently, until
// 2026-12-29: whole.cpp's thirteen whole numbers were written as part.cpp's floats are, "1.000000" for "1".
#include "lib.h"
#include "part.h"
#include "whole.h"

int main()
{
  if (whole() != "item 1 kind 2 unit 3 alias 4 own 5 constant 6 state 7 directive 8 declaration 9 template 10 special 11 member 12 weight 13")
    return 1;
  if (part() != "item 1.500000 kind 2.500000 unit 3.500000 alias 4.500000 own 5.500000 constant 6.500000 state 7.500000 directive 8.500000 "
                "declaration 9.500000 template 10.500000 special 11.500000 member 12.500000 weight 13.500000")
    return 2;
  return 0;
}
