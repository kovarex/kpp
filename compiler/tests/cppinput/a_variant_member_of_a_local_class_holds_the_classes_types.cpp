// A std::variant member of a class declared in a function's body is a union declared in the class, named through it
// where the body names it (`AddResult::New_dataVariant::Array`, also in the class's own functions), and an
// alternative's type that the class, or a class around it, declares is written through that class (`AddResult::Single`,
// `Outer::Inner::Kind`); one that a class of the body is stays as written (Leaf), one of a namespace is qualified
// (Single in Inner, the global one). Blender's geometry_fields.cc has `struct AddResult { struct Single {...}; struct
// Array {...}; std::variant<Single, Array> new_data; }` in a function's body: its union was written `{Single,
// ::Single}, {Array, ::blender::Array}` and the body's uses `New_dataVariant::Array`, "'New_dataVariant' is not
// declared"; where only the class's own functions read it, the union held the global Single without an error (c.value()
// 100 where C++ has 0).
#include <cstdio>
#include <variant>

struct Single {
  int v = 100;
};
struct Leaf {
  int z = 300;
};

namespace geo {
struct Array {
  int w = 200;
};

int run()
{
  struct AddResult {
    int index;
    struct Single {
      int v;
    };
    struct Array {
      int w;
    };
    std::variant<Single, Array> new_data;

    int value() const
    {
      if (std::holds_alternative<Single>(new_data))
        return std::get<Single>(new_data).v;
      return std::get<Array>(new_data).w;
    }
  };
  struct Outer {
    struct Inner {
      enum Kind { Third = 7, Fourth = 8 };
      std::variant<Kind, Single> x;
    };
  };
  struct Leaf {
    int z;
  };
  struct Holder {
    std::variant<Leaf, int> h;
  };
  AddResult a{3, AddResult::Single{5}};
  AddResult b{4, AddResult::Array{7}};
  AddResult c{5};
  int got = 0;
  if (auto *p = std::get_if<AddResult::Array>(&b.new_data))
    got = p->w;
  Outer::Inner in;
  in.x = Outer::Inner::Fourth;
  Outer::Inner global;
  global.x = Single{};
  Holder holder;
  int leaf = std::get<Leaf>(holder.h).z;
  holder.h = 9;
  printf("%d %d %d %d %d %d %d %d %d %d %d\n", int(b.new_data.index()), int(a.new_data.index()), got,
         std::get<AddResult::Single>(a.new_data).v, std::get<AddResult::Single>(c.new_data).v,
         a.value() + b.value() * 10, c.value(), int(std::get<Outer::Inner::Kind>(in.x)), std::get<Single>(global.x).v,
         leaf, std::get<int>(holder.h));
  return int(b.new_data.index()) + got + std::get<AddResult::Single>(a.new_data).v * 10 +
         std::get<AddResult::Single>(c.new_data).v * 100 + c.value() * 100 +
         int(std::get<Outer::Inner::Kind>(in.x)) * 1000 + leaf + std::get<Single>(global.x).v * 10000;
}
}  // namespace geo

int main()
{
  return geo::run() == 1 + 7 + 50 + 0 + 8000 + 0 + 1000000 ? 0 : 1;
}
