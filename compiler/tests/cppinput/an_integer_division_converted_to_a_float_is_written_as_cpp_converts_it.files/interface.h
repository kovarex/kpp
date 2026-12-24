#pragma once
// A header's macros that the conversion writes out at their uses (Blender's UI_interface_c.hh and node_intern.hh).
struct UserDef
{
  int widget_unit;
  float scale_factor;
};

extern UserDef U;

#define UI_UNIT_Y ((void)0, U.widget_unit)
#define UI_SCALE_FAC ((void)0, U.scale_factor)
#define NODE_DYS (U.widget_unit / 2)
