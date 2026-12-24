// cppinput: an operator== written as its operands' != negated (`return !(a != b);`, Blender's RawMaskIterator, Map's
// and Set's iterators, Freestyle's FrsMaterial) leaves the test to the !=: the != is made the ==, each of its returns
// negated, and the == goes, a != b being !(a == b); the converter kept the != for review, an error in kpp. Also an !=
// with no == whose body is more than a return (Blender's workbench View3DShading) is made the == the same way, and
// one whose == is its loop statement by statement, each return negated (Freestyle's Vec), is dropped
#include <cassert>

struct RawMaskIterator
{
  long segment_i = 0;
  short index_in_segment = 0;
};

inline bool operator!=(const RawMaskIterator& a, const RawMaskIterator& b)
{
  return a.segment_i != b.segment_i || a.index_in_segment != b.index_in_segment;
}

inline bool operator==(const RawMaskIterator& a, const RawMaskIterator& b) { return !(a != b); }

class SlotIterator
{
public:
  SlotIterator(const int* slots, long total, long current) : slots_(slots), total_slots_(total), current_slot_(current) {}

  friend bool operator!=(const SlotIterator& a, const SlotIterator& b)
  {
    assert(a.slots_ == b.slots_);
    assert(a.total_slots_ == b.total_slots_);
    return a.current_slot_ != b.current_slot_;
  }

  friend bool operator==(const SlotIterator& a, const SlotIterator& b) { return !(a != b); }

private:
  const int* slots_;
  long total_slots_;
  long current_slot_;
};

class Material
{
public:
  Material(float shininess, int priority) : Shininess(shininess), Priority(priority) {}
  float diffuse(int i) const { return Diffuse[i]; }
  void setDiffuse(int i, float value) { Diffuse[i] = value; }

  bool operator!=(const Material& m) const
  {
    if (Shininess != m.Shininess)
    {
      return true;
    }
    if (Priority != m.Priority)
    {
      return true;
    }
    for (int i = 0; i < 4; i++)
    {
      if (Diffuse[i] != m.diffuse(i))
      {
        return true;
      }
    }
    return false;
  }
  bool operator==(const Material& m) const { return (!((*this) != m)); }

private:
  float Diffuse[4] = {0, 0, 0, 0};
  float Shininess;
  int Priority;
};

struct Shading
{
  int type = 0;
  int flag = 0;
  float light = 0;
  int unused = 0;
};

namespace workbench
{
// (only the members the workbench uses)
static bool operator!=(const Shading& a, const Shading& b)
{
  if (a.type != b.type)
  {
    return true;
  }
  if (a.flag != b.flag)
  {
    return true;
  }
  return a.light != b.light;
}

bool settingsChanged(const Shading& a, const Shading& b) { return a != b; }
}

template<class T, unsigned N> class Vec
{
public:
  T& operator[](unsigned i) { return coord[i]; }
  const T& operator[](unsigned i) const { return coord[i]; }

  bool operator==(const Vec<T, N>& v) const
  {
    for (unsigned i = 0; i < N; i++)
    {
      if (coord[i] != v[i])
      {
        return false;
      }
    }
    return true;
  }

  bool operator!=(const Vec<T, N>& v) const
  {
    for (unsigned i = 0; i < N; i++)
    {
      if (coord[i] != v[i])
      {
        return true;
      }
    }
    return false;
  }

private:
  T coord[N] = {};
};

int main()
{
  RawMaskIterator r1{1, 2}, r2{1, 2}, r3{1, 3};
  if (r1 != r2 || !(r1 != r3) || !(r1 == r2) || r1 == r3)
    return 1;
  int slots[4] = {};
  SlotIterator s1(slots, 4, 1), s2(slots, 4, 1), s3(slots, 4, 2);
  if (s1 != s2 || !(s1 != s3) || !(s1 == s2) || s1 == s3)
    return 2;
  Material m1(0.5f, 1), m2(0.5f, 1), m3(0.5f, 2), m4(0.5f, 1);
  m4.setDiffuse(3, 1.0f);
  if (m1 != m2 || !(m1 != m3) || !(m1 == m2) || m1 == m4 || !(m1 != m4))
    return 3;
  Shading a, b, c;
  b.unused = 7;
  c.light = 1;
  if (workbench::settingsChanged(a, b) || !workbench::settingsChanged(a, c))
    return 4;
  Vec<float, 3> v1, v2, v3;
  v3[2] = 1;
  if (v1 != v2 || !(v1 != v3) || !(v1 == v2) || v1 == v3)
    return 5;
  return 0;
}
