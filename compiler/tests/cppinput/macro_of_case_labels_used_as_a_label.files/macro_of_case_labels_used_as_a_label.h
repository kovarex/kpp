// A macro of case labels, as Blender's DNA_ID_enums.h defines IDP_ANY_STRUCT_TYPE_CASE for the property types that are
// structs, used as a label: `IDP_ANY_STRUCT_TYPE_CASE: {`.
#pragma once

#define STRUCT_BASE 64

typedef enum PropertyType {
  PROPERTY_STRING = 0,
  PROPERTY_INT = 1,
  PROPERTY_FLOAT = 2,
  PROPERTY_CURVE = STRUCT_BASE + 0,
  PROPERTY_BAND = STRUCT_BASE + 1,
  PROPERTY_PROFILE = STRUCT_BASE + 2,
} PropertyType;

#define ANY_STRUCT_PROPERTY_CASE \
  case PROPERTY_CURVE: \
  case PROPERTY_BAND: \
  case PROPERTY_PROFILE

enum class Shape { Circle, Square, Star, Moon };

#define ROUND_SHAPE_CASE case Shape::Circle: case Shape::Moon
