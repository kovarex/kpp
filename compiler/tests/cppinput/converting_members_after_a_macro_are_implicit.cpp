// cppinput: a converting constructor and a conversion operator whose declaration starts with a macro written out at its
// use (`FORCE_INLINE Vector3(Scalar x)`, `FORCE_INLINE operator Scalar *()`) are implicit, as ones without the macro are:
// `implicit` goes before the macro's text, and a macro before the class's name and `(` is no return type. Bullet's
// btVector3 writes `SIMD_FORCE_INLINE operator btScalar*()`: the `implicit` written there went with the macro's text, so
// `v[i]` (the built-in subscript through the conversion) did not compile, 1,554 errors of kpp's check of Blender's
// conversion.
#define FORCE_INLINE inline

typedef double Scalar;

class Vector3
{
 public:
  Scalar m[4] = {0, 0, 0, 0};

  FORCE_INLINE Vector3() {}
  FORCE_INLINE Vector3(Scalar x)
  {
    m[0] = x;
  }
  FORCE_INLINE operator Scalar *()
  {
    return &m[0];
  }
  FORCE_INLINE operator const Scalar *() const
  {
    return &m[0];
  }
};

Scalar first(const Vector3 &v)
{
  return v[0];
}

int main()
{
  Vector3 v = 2.0;
  v[1] = 3;
  return first(v) + v[1] + first(4.0) == 9 ? 0 : 1;
}
