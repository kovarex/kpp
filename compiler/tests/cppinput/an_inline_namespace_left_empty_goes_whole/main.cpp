#include "sink.h"
#include "entry.h"
int main() { return lib::Entry().value() == 7 && sinks() == 1 ? 0 : 1; }
