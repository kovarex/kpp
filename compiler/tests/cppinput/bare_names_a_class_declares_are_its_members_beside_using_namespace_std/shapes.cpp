#include "shapes.h"

void Region::intersect(const Region& rhs)
{
    if (min.x < rhs.min.x) min.x = rhs.min.x;
    if (min.y < rhs.min.y) min.y = rhs.min.y;
    if (max.x > rhs.max.x) max.x = rhs.max.x;
    if (max.y > rhs.max.y) max.y = rhs.max.y;
}

void Surface::copy(const Surface& rhs)
{
    data = rhs.data;
}

bool Trim::valid() const
{
    return begin < end;
}

int Range::pick() const
{
    return min(lo, hi);
}

int clampToTen(int value)
{
    if (value <= 10) goto end;
    value = 10;
end:
    return value;
}
