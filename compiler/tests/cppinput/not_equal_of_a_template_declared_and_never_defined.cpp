// cppinput: an operator!= of a template declared and never defined beside an == declared alike (libmv's scoped_array,
// Google's way to forbid comparing two kinds of it: `template <typename T2> bool operator!=(scoped_array<T2> const&
// p2) const;`, private) is called by no program that builds, and is dropped: kpp's a != b, !(a == b), finds that ==,
// as undefined and as private; the converter kept it for review, an error in kpp
template<class T> class scoped_array
{
public:
  explicit scoped_array(T* p = nullptr) : array_(p) {}
  ~scoped_array() { delete[] array_; }
  T& operator[](long i) const { return array_[i]; }
  T* get() const { return array_; }
  bool operator==(T* p) const { return array_ == p; }

private:
  T* array_;

  // Forbid comparison of different scoped_array types.
  template<typename T2>
  bool operator==(scoped_array<T2> const& p2) const;
  template<typename T2>
  bool operator!=(scoped_array<T2> const& p2) const;
};

int main()
{
  scoped_array<int> a(new int[2]);
  a[1] = 3;
  return a[1] == 3 && !(a == nullptr) ? 0 : 1;
}
