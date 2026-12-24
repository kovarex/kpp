#include "lib.h"
#include "others.h"
namespace lib
{
const char* nameOf(const Handle& handle) { return handle.value ? "handle" : "no handle"; }
int widthOf(double value) { return int(value) + 100; }
int otherWidth() { return widthOf(1.5); } // lib's, which this file declares
int abs(double value) { return int(value) + 1000; }
Handle cosh(const Handle& handle) { return Handle(handle.value + 1); }
const char* nameOf(int) { return "number"; }
int hashOf(const Handle& handle) { return handle.value + 700; }
int markOf(int value) { return value + 800; }
int divideOf(int value) { return value + 1100; }
namespace inner
{
int depthOf(double value) { return int(value) + 200; }
int heightOf(double value) { return int(value) + 300; }
int spanOf(int value) { return value + 900; }
}
static int sizeOf(double value) { return int(value) + 400; }
int size() { return sizeOf(1.5); }
}
int lineOf(int value) { return value + 1000; }
