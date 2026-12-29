#include "Reporter.h"
Reporter::Reporter(int base) : base(base) {}
int Reporter::start(int n) { return this->base + n; }
int Reporter::count() { return 3; }
