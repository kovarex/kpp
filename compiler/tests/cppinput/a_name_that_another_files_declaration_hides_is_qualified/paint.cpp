#include "paint.h"
namespace geo::shapes
{
int scaled(int value) { return value * 7; }
int drawn() { return Style().width * 10000 + limit * 100 + scaled(1) + Style::count; }
}
