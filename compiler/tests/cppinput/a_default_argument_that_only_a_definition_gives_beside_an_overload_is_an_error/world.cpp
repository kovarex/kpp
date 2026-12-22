#include "world.h"
int World::run(int group, bool wait = true) { return wait ? group * 10 : group; }
int World::other(int group, int count = 7) { return group + count; }
int World::other(long group) { return int(group) * 1000; }
int shared(int value, int by = 4) { return value * by; }
int shared(long value) { return int(value) * 100; }
int ticked(World& world) { return world.other(1) + world.run(1, true) + shared(1); }
