#pragma once
#define ROUNDED(value) roundedOf(value)
// Each finds its function by an argument of the instance.
template <class T> int describedTwice(const T& value) { return 2 * describe(value); }
template <class T> int roundedTwice(const T& value) { return 2 * ROUNDED(value); }
