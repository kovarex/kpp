// cppinput: `out += text` of a std::string in a program that has an operator<< of its own for a std::string calls the
// library's operator (until 2026-12-29 it was written `out << text`, which called the program's: in that operator
// itself without end)
#include <string>
#include <string_view>

std::string& operator<<(std::string& out, const std::string& text)
{
  out += '[';
  out += text;
  out += "]";
  return out;
}

struct Name
{
  std::string text;
  friend std::string& operator<<(std::string& out, const Name& name)
  {
    out += "name ";
    out += name.text;
    return out;
  }
};

static std::string joined(const char* first, bool yes, unsigned char last)
{
  std::string out;
  out += first;
  out += yes ? "+" : "-";
  (out += 'a') += 'b';
  out += last;
  std::string* there = &out;
  *there += std::string("end") + "!";
  return out;
}

struct Holder
{
  std::string texts[2];
  void add(const std::string& text)
  {
    texts[1] += text; this->texts[0] += texts[1];
  }
};

int main()
{
  std::string all;
  all << std::string("one");
  all << Name{"two"};
  all += "three";
  std::string_view view = " four";
  all += view;
  if (all != "[one]name twothree four")
    return 1;
  if (joined("x", true, 'c') != "x+abcend!")
    return 2;
  Holder holder;
  holder.add("p");
  holder.add("q");
  return holder.texts[0] == "ppq" && holder.texts[1] == "pq" ? 0 : 3;
}
