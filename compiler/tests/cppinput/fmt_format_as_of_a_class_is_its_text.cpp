// cppinput: a class's {fmt} text that the program's format_as gives (Blender's `std::string_view format_as(StringRef
// str)`, which {fmt} finds by the argument's namespace) is the class's appendTo, `out << format_as(*this)`, and so is
// the text of a class that a constructor of that class takes, public and not explicit, as {fmt}'s call converts it
// (StringRefNull's: `out << format_as(StringRef(*this))`), but where the class has a format_as of its own, which C++
// prefers. Before, a field of such a class wrote the class as it is, "has no appendTo". A run-time format's value of
// such a class is its text too, and the member after which its appendTo is written, StringRef's operator[] here, is
// no member whose value the field writes (as a formatter's base() is).
#include <string>
#include <string_view>

namespace blender {

class StringRefBase {
 protected:
  const char *data_;
  int size_;

  StringRefBase(const char *data, int size) : data_(data), size_(size) {}

 public:
  const char *data() const
  {
    return data_;
  }

  int size() const
  {
    return size_;
  }

  operator std::string_view() const
  {
    return std::string_view(data_, size_t(size_));
  }
};

class StringRefNull : public StringRefBase {
 public:
  StringRefNull(const char *str) : StringRefBase(str, int(std::string_view(str).size())) {}
};

class Name {
 public:
  std::string text;

  explicit Name(const char *str) : text(str) {}
};

class StringRef : public StringRefBase {
 public:
  StringRef(StringRefNull other) : StringRefBase(other.data(), other.size()) {}
  StringRef(const char *str) : StringRefBase(str, int(std::string_view(str).size())) {}
  StringRef(const Name &name) : StringRefBase(name.text.data(), int(name.text.size())) {}

  char operator[](int index) const
  {
    return data_[index];
  }
};

/* Support using the `fmt` library with StringRef and implicitly also StringRefNull. */
inline std::string_view format_as(StringRef str)
{
  return str;
}

inline std::string format_as(const Name &name)
{
  return "name:" + name.text;
}

namespace nodes {

class Key {
 public:
  int id;

  Key(int id) : id(id) {}
};

inline int format_as(const Key key)
{
  return key.id * 10;
}

}  // namespace nodes

}  // namespace blender

int main()
{
  int failures = 0;
  blender::StringRef ref = "mesh";
  blender::StringRefNull null_terminated = "curve";
  blender::Name name("cube");
  blender::nodes::Key key(4);
  if (fmt::format("[{}]", ref) != "[mesh]")
    ++failures;
  if (fmt::format("[{:>7}|{:<6}]", null_terminated, ref) != "[  curve|mesh  ]")
    ++failures;
  if (fmt::format("{} {}", name, key) != "name:cube 40")
    ++failures;
  if (fmt::to_string(null_terminated) != "curve")
    ++failures;
  std::string pattern = "<{:>6}|{}>";
  if (fmt::format(fmt::runtime(pattern), ref, ref[1]) != "<  mesh|e>")
    ++failures;
  return failures;
}
