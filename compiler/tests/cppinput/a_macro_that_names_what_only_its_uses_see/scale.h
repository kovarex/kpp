#pragma once
struct UserDef
{
  float scale;
  int unit;
};
extern UserDef U;
#define UI_SCALE ((void)0, U.scale)
#define UI_UNIT ((void)0, U.unit)
