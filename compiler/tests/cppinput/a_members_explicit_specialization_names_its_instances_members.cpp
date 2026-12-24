// In an explicit specialization of a class template's member, a bare name is found in the instance's bases, a dependent
// one's too (fast_float's binary_format<double>), before a namespace's of the same name.
template <typename T> struct Tables;
template <> struct Tables<double>
{
  static constexpr int limits[] = {10, 20, 30};
  static int shared() { return 64; }
  int held = 5;
};
template <> struct Tables<float>
{
  static constexpr int limits[] = {1, 2, 3};
  static int shared() { return 32; }
  int held = 6;
};
constexpr int limits[] = {7, 8, 9};
int shared() { return 1; }

template <typename T>
struct Format : Tables<T>
{
  static int at(int power);
  int all() const;
  int own = 1;
};
template <> int Format<double>::at(int power) { return limits[power]; }
template <> int Format<float>::at(int power) { return limits[power]; }
template <> int Format<double>::all() const { return shared() + held + own; }
template <> int Format<float>::all() const { return shared() + held + own; }

int main()
{
  Format<double> d;
  Format<float> f;
  return d.at(1) == 20 && f.at(1) == 2 && d.all() == 70 && f.all() == 39 && limits[0] == 7 && ::shared() == 1 ? 0 : 1;
}
