// The ids as the SDK's guiddef.h declares them, for interface_id_compared_by_name.cpp.
#pragma once

struct IID
{
  unsigned long Data1;
  unsigned short Data2;
  unsigned short Data3;
  unsigned char Data4[8];
};

const IID IID_IThing = {1, 2, 3, {4, 5, 6, 7, 8, 9, 10, 11}};
const IID IID_IOther = {2, 2, 3, {4, 5, 6, 7, 8, 9, 10, 11}};
