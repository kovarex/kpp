#pragma once
class World
{
public:
  int run(int group, bool wait);
  int step(int group, int count, int size = 4);
  static double scaled(double value, double by, const char* unit);
  int named(int group, int count);
  int one(int group, int count);
  int one(const char* name, int group, int count);
  World();
  World(int start, bool counted);
  int total;
};
int shared(int value, int by);
int shared(int value, int by, int more);
