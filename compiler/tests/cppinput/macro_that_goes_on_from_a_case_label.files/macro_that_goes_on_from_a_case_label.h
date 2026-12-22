// A macro of a label's value and more labels, as Blender's DNA_object_types.h defines OB_DATA_SUPPORT_ID_CASE for the
// types of an object's data, used after a `case`: `case OB_DATA_SUPPORT_ID_CASE: {`.
#pragma once

enum IdType { ID_MESH = 7, ID_CURVE = 9, ID_LAMP = 12, ID_SCENE = 20, ID_IMAGE = 21 };

#define OBJECT_DATA_CASE \
  ID_MESH: \
  case ID_CURVE: \
  case ID_LAMP
