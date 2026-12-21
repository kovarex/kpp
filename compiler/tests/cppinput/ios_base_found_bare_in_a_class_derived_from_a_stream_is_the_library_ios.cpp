// cppinput: in a class derived from a stream of the library, and in its member functions defined outside it, C++ finds
// `ios_base` bare: the injected name of the stream's base std::ios_base. It is the library's std::Ios, as Blender's
// blenlib fstream, derived from std::fstream, writes its open modes (`ios_base::openmode mode = ios_base::in |
// ios_base::out`). Also through a class of the program derived from such a class, and beside a namespace's own
// ios_base, which C++ finds after the class's bases; a class that is no stream's finds the namespace's.
#include <cstdio>
#include <fstream>

namespace blender {
class fstream : public std::fstream {
 public:
  fstream() = default;
  explicit fstream(const char *filepath, std::ios_base::openmode mode = ios_base::in | ios_base::out);
  void open(const char *filepath, ios_base::openmode mode = ios_base::in | ios_base::out);
};

fstream::fstream(const char *filepath, std::ios_base::openmode mode)
{
  this->open(filepath, mode);
}

void fstream::open(const char *filepath, ios_base::openmode mode)
{
  std::fstream::open(filepath, mode);
}

struct ios_base {
  static const int in = 7;
};

class truncating_fstream : public fstream {
 public:
  explicit truncating_fstream(const char *filepath) : fstream(filepath, ios_base::out | ios_base::trunc) {}
};

struct Reader {
  int mode() const { return ios_base::in; }
};
}

int main()
{
  const char *name = "ios_base_found_bare_in_a_class_derived_from_a_stream.tmp";
  {
    blender::truncating_fstream out(name);
    if (!out.is_open())
      return 1;
    out << "42\n";
  }
  int value = 0;
  {
    blender::fstream in(name, std::ios_base::in);
    if (!in.is_open())
      return 2;
    in >> value;
  }
  std::remove(name);
  return value == 42 && blender::Reader().mode() == 7 ? 0 : 3;
}
