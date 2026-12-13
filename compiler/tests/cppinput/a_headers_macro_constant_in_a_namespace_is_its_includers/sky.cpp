// A file that includes world.h alone, whose MAX_MTEX is world.h's own (main.cpp includes node.h first, whose MAX_MTEX it
// reads, and none of world.h's).
#include "world.h"

int sky_textures() { return MAX_MTEX; }
