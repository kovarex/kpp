#pragma once
struct Base
{
  int run(int group) { return group; }
};
class World : public Base
{
public:
  using Base::run;
  int run(int group, bool wait);
  int other(int group, int count);
  int other(long group);
};
int shared(int value, int by);
int shared(long value);
