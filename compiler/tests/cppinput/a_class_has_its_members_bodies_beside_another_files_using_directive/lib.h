#pragma once
namespace unit
{
struct Reporter
{
  virtual ~Reporter() = default;
  virtual int start(int n) = 0;
};
int runAll(Reporter& r);
}
