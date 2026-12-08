#pragma once

struct Point {
  int flag;
  int value;
};

struct Edit {
  Point *points;
  int totpoint;
};

#define POINT_HIDE 1

#define POINT_P \
  [[maybe_unused]] Point *point; \
  int p
#define LOOP_POINTS for (p = 0, point = edit->points; p < edit->totpoint; p++, point++)
#define LOOP_VISIBLE_POINTS \
  LOOP_POINTS \
    if (!(point->flag & POINT_HIDE))
