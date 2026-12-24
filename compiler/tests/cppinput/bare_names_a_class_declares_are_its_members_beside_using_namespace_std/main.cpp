#include "shapes.h"

int clampToTen(int value);

int main()
{
    Node a, b;
    a.next = &b;
    b.prev = &a;
    Region r{{0, 0}, {10, 10}};
    r.intersect(Region{{2, 3}, {8, 20}});
    if (r.width() != 6 || r.min.y != 3 || r.max.y != 10)
        return 1;
    int x = 5;
    Surface s, t;
    t.data = &x;
    s.copy(t);
    if (s.data != &x)
        return 2;
    Trim trim;
    if (!trim.valid())
        return 3;
    Range range;
    range.lo = 2;
    range.hi = 7;
    if (range.pick() != 7)
        return 4;
    if (clampToTen(12) != 10 || clampToTen(4) != 4)
        return 5;
    return a.next == &b && b.prev == &a ? 0 : 6;
}
