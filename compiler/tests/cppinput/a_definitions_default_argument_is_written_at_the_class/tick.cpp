// cppinput: a default argument that a member function's definition gives, in another file than its class, where the calls after
// it have it (Unreal's LevelTick.cpp: `void UWorld::RunTickGroup(ETickingGroup Group, bool bBlockTillComplete = true)`,
// declared in World.h without it), is written at the class's declaration, as kpp's declarations in two files do not add up. One
// that names something stays (most)
#include "world.h"
const int most = 7;
int World::run(int group, bool wait = true)
{
  total += group;
  return wait ? group * 10 : group;
}
int World::step(int group, int count = -1, int size) { return group * 100 + count * 10 + size; }
double World::scaled(double value, double by = (0.5), const char* unit = "m") { return unit[0] == 'm' ? value * by : -1; }
int World::named(int group, int count = most) { return group + count; }
int World::one(int group, int count = 2) { return group * count; }
int World::one(const char* name, int group, int count) { return name[0] + group * count; }
World::World() : total(0) {}
World::World(int start, bool counted = true) : total(counted ? start : 0) {}
int shared(int value, int by = 3) { return value * by; }
int shared(int value, int by, int more) { return value * by + more; }
int ticked(World& world)
{
  World second(5);
  return world.run(1) + world.run(2, false) + world.step(3) + int(World::scaled(8)) + world.named(5, 1) + world.one(6) + second.total + shared(7);
}
