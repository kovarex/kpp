#pragma once
#include "lib.h"
class Reporter : public unit::Reporter
{
public:
  Reporter(int base);
  int start(int n) override;
  static int count();
private:
  int base;
};
