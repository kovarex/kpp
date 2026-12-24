#pragma once

namespace base
{
struct Vec
{
  int x = 0;
};
}

namespace lib
{
enum Kind
{
  Point = 1,
  Line = 2
};
struct Size
{
  int x = 0;
};
struct Out
{
  int written = 0;
};
inline Out& operator<<(Out& out, int x)
{
  out.written = 10 * out.written + x;
  return out;
}
inline base::Vec operator-(const base::Vec& a, const base::Vec& b) { return {a.x - b.x}; }

namespace shader
{
// No argument finds these: Out, Kind and Size are lib's, Vec is base's.
inline Out& operator<<(Out& out, Kind kind)
{
  out.written = 10 * out.written + int(kind) + 5;
  return out;
}
inline bool operator==(const Size& a, const Size& b) { return a.x / 10 == b.x / 10; }
inline base::Vec operator-(const base::Vec& a) { return {-a.x}; }
// (one that no file writes)
inline Size operator%(const Size& a, int b) { return {a.x % b}; }

// Its class finds this one.
struct Name
{
  int letters = 4;
};
inline Size operator*(const Name& name, int x) { return {name.letters * x}; }
}

int drawn();
int nearer();
int hidden();
int plain();
}
