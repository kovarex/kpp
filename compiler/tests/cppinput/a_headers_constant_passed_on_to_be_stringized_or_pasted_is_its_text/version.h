#pragma once

#define VERSION_MAJOR 2
#define LIMIT (VERSION_MAJOR * 8)
// (a text on the line after its name's, as Blender's text_format.hh writes FMT_CONT_ALL: the white space around it is
// no part of it)
#define MASK \
  (LIMIT | 1)
