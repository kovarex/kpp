#pragma once

// Mantaflow's preprocessed/general.h: global functions named as the library's sort, which sort their arguments in place
template<class T> inline void sort(T &a, T &b)
{
	if (b < a) { T t = a; a = b; b = t; }
}
template<class T> inline void sort(T &a, T &b, T &c, T &d)
{
	sort(a, b); sort(c, d); sort(a, c); sort(b, d); sort(b, c);
}
