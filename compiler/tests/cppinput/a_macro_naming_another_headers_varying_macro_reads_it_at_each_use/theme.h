// The preferences, which the user changes while the program runs (Blender's DNA_userdef_types.h and DNA_theme_types.h).
#pragma once

struct UserDef
{
  float scale_factor;
};

extern UserDef U;

#define UI_SCALE_FAC ((void)0, U.scale_factor)
