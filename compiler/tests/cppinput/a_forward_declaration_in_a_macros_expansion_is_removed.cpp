// kpp needs no forward declaration, and the conversion removes each whose definition its parse sees. It parses no macro's
// expansion, which may hold the declaration (`struct Local`, for the `;` after the use, without the `private` of a source
// file's own type: "declared without private here and private at ...") or the definition of what the code declares. A type
// that no file defines keeps its declaration, and so do C++'s functions, one of whose overloads may be defined nowhere.
#define DECLARE(kind, name) kind name;
#define DEFINE_COUNT(type)                                        \
  int countOf(const type& object)                                 \
  {                                                               \
    return object.count;                                          \
  }                                                               \
  struct type
#define DEFINE_COUNTER(type, number) \
  struct type                        \
  {                                  \
    int count = number;              \
  };

struct Made;
class Opaque;

int countOf(const Made& made);
int countOf(const Opaque& opaque);
int countThrough(const Made* made);

namespace
{
struct Local
{
  int count = 2;
};

DEFINE_COUNT(Local);
DECLARE(struct, Later)
int countLater(const Later* later);

struct Later
{
  int count = 3;
};

int countLater(const Later* later)
{
  return later->count;
}
}

namespace shapes
{
DECLARE(enum class, Kind : unsigned char)
DECLARE(class, Circle)
DECLARE(class, Region)

enum class Kind : unsigned char
{
  Round,
  Square
};

class Circle
{
public:
  Kind kind = Kind::Square;
  const Region* region = nullptr;
};
}

DEFINE_COUNTER(Made, 4)
DEFINE_COUNT(Made);

int countThrough(const Made* made)
{
  return countOf(*made);
}

int main()
{
  Local local;
  Later later;
  Made made;
  shapes::Circle circle;
  return countOf(local) + countLater(&later) + countThrough(&made) == 9 && circle.kind == shapes::Kind::Square &&
         !circle.region ? 0 : 1;
}
