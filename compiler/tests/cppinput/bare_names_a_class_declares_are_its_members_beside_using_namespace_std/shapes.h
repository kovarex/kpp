#pragma once
#include "common.h"

namespace shapes
{
struct Node
{
    LIST_ITEM(Node);
    int value = 0;
};

struct Region
{
    struct {
        int x, y;
    } min;

    struct {
        int x, y;
    } max;

    void intersect(const Region& rhs);
    int width() const { return max.x - min.x; }
};

struct Surface
{
    union {
        int* data = nullptr;
        unsigned* words;
    };
    void copy(const Surface& rhs);
};

struct Trim
{
    float begin = 0.0f;
    float end = 1.0f;
    bool valid() const;
};

// Its own min, which returns the larger: a call of it that became std::min's would return the smaller, silently.
struct Range
{
    int lo = 0, hi = 0;
    int min(int a, int b) const { return a > b ? a : b; }
    int pick() const;
};
}
