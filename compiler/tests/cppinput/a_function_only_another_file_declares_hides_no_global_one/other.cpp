#include "lib.h"
namespace lib
{
const char* nameOf(const Handle& handle) { return handle.value ? "handle" : "no handle"; }
int widthOf(double value) { return int(value) + 100; }
int otherWidth() { return widthOf(1.5); } // lib's, which this file declares
int abs(double value) { return int(value) + 1000; }
namespace inner
{
int depthOf(double value) { return int(value) + 200; }
int heightOf(double value) { return int(value) + 300; }
}
static int sizeOf(double value) { return int(value) + 400; }
int size() { return sizeOf(1.5); }
}
