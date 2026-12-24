// cppinput: a member function named in capitals whose `const`, `override` or `final` follows its parameters is a function, not a
// macro of specifier words the parse passes over (Chaos' `const FSolverVec3& DP() const { return State.DP; }`)
struct Vec { int x; };
struct Body
{
  inline const Vec& DP() const { return d; }
  inline void SetDP(const Vec& v) { d = v; }
  void AND(const Body& other, Body& result) const;
  virtual int DDX(int X) const { return X + 1; }
  virtual int DDY(int X) { return X + 1; }
  virtual int DDZ(int X) { return X + 1; }
  void CFN(int, const Vec&) const {}
  int FN(int a) { return a; }
  [[nodiscard]] float EWA(unsigned level, float uv) const;
  Vec d{3};
};
struct Derived : Body
{
  int DDX(int X) const override { return X + 2; }
  int DDY(int X) override { return X + 3; }
  int DDZ(int X) final { return X + 4; }
};
void Body::AND(const Body& other, Body& result) const { result.d.x = d.x & other.d.x; }
float Body::EWA(unsigned level, float uv) const { return level * uv; }
int main()
{
  Body b, c, r;
  c.d.x = 6;
  b.AND(c, r);
  Derived e;
  return b.DP().x == 3 && r.DP().x == 2 && e.DDX(1) == 3 && e.DDY(1) == 4 && e.DDZ(1) == 5 && b.FN(2) == 2 && b.EWA(2, 1.5f) == 3.0f ? 0 : 1;
}
