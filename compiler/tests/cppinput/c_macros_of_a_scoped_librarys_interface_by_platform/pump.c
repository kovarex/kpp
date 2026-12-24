#include "pump.h"

int pump_level(const PUMP *pump) { return pump ? pump->level : 6; }
int pump_push(PUMP *pump, int by) { return pump->level += by; }
