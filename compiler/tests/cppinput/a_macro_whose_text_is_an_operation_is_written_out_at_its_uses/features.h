// (a header's macros, which its includer's code names, in the header's namespace and outside it)
#pragma once

#define HEADER_SUM 1 + 2
#define FLAG_SHIFTED 1u << 1

// Cycles' bvh_traversal.h: the features a traversal is made for, which its code tests with `&`
#define BVH_MOTION 1
#define BVH_HAIR 2
#define BVH_POINTCLOUD 4
#define BVH_FUNCTION_FEATURES BVH_MOTION | BVH_HAIR

namespace scene {

// (Blender's UI_interface_c.hh, in its namespace: UI_TOOLBAR_WIDTH)
#define TOOLBAR_MARGIN 3
#define TOOLBAR_COLUMN 4
#define TOOLBAR_WIDTH TOOLBAR_MARGIN + TOOLBAR_COLUMN

int toolbar_pixels(int scale);

}  // namespace scene
