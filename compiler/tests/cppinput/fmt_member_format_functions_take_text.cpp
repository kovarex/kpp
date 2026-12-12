// cppinput: a class's own {fmt} format functions take a Text, as a namespace's do (Blender's ErrorMessages::add, the obj
// exporter's FormatHandler::write_impl and the ply exporter's FileBuffer::write_fstring): their calls through `.`, `->`
// and bare in a member function, a derived class's too, are the pieces, a format behind fmt::runtime of a literal too;
// a call of no value is the overload that takes a string, as C++ prefers a function that is no template, its literal
// kept with its braces. A body's `fmt::format_to(fmt::appender(buf), format, values...)` is `buf << text` and
// `fmt::format_to(it, format, values...)` of another iterator `std::formatTo(it, text)`.
#include <string>
#include <utility>
#include <vector>

class ErrorMessages
{
 public:
  std::vector<std::string> messages;

  void add(std::string message)
  {
    messages.push_back(std::move(message));
  }

  template<typename... T> void add(fmt::format_string<T...> fmt, T &&...args)
  {
    this->add(fmt::format(fmt, std::forward<T>(args)...));
  }
};

class FileBuffer
{
 public:
  std::string text;

  template<typename... T> void write_fstring(fmt::format_string<T...> fmt, T &&...args)
  {
    fmt::memory_buffer buf;
    fmt::format_to(fmt::appender(buf), fmt, std::forward<T>(args)...);
    text += fmt::to_string(buf);
  }

  void write_header(const std::string &name, int count)
  {
    write_fstring("element {} {}\n", name, count);
  }
};

class AsciiBuffer : public FileBuffer
{
 public:
  void write_vertex(float x, float y)
  {
    write_fstring("{:.3f} {:.3f}\n", x, y);
  }
};

template<typename... T>
static std::string with_indices(const std::vector<int> &indices, fmt::format_string<T...> fmt, T &&...args)
{
  fmt::memory_buffer buffer;
  fmt::appender dst(buffer);
  fmt::format_to(dst, fmt, std::forward<T>(args)...);
  fmt::format_to(dst, " at indices: ");
  for (size_t i = 0; i < indices.size(); i++) {
    if (i != 0) {
      fmt::format_to(dst, ", ");
    }
    fmt::format_to(dst, "{}", indices[i]);
  }
  return fmt::to_string(buffer);
}

int main()
{
  int failures = 0;
  ErrorMessages errors;
  errors.add("Edge {} has equal vertex indices {}", 3, 4);
  errors.add(fmt::runtime("Edge {} is a duplicate of {}"), 5, 2);
  errors.add("Faces {{0}} start at 0");
  std::string owned = "owned {}";
  errors.add(owned);
  ErrorMessages *pointer = &errors;
  pointer->add("{} faces", 7);
  if (errors.messages.size() != 5 || errors.messages[0] != "Edge 3 has equal vertex indices 4" ||
      errors.messages[1] != "Edge 5 is a duplicate of 2" || errors.messages[2] != "Faces {{0}} start at 0" ||
      errors.messages[3] != "owned {}" || errors.messages[4] != "7 faces")
    ++failures;
  AsciiBuffer buffer;
  buffer.write_header("vertex", 2);
  buffer.write_vertex(1.5f, -2.0f);
  buffer.write_fstring("end {{}}\n");
  if (buffer.text != "element vertex 2\n1.500 -2.000\nend {}\n")
    ++failures;
  std::vector<int> bad = {1, 2};
  if (with_indices(bad, "{} bad", 2) != "2 bad at indices: 1, 2")
    ++failures;
  return failures;
}
