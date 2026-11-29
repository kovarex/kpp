// Squirrel's sqobject.h: `#define CHAINABLE_OBJ SQCollectable`, the base of its collectable objects. A macro whose body
// names a type is that type's other name, an alias: written a constant, the class's base was a variable.
struct Collectable
{
  virtual ~Collectable() {}
  int marks = 1;
};

#define CHAINABLE_OBJ Collectable

class Delegable : public CHAINABLE_OBJ
{
public:
  int delegates = 2;
};

int main()
{
  Delegable d;
  return d.marks + d.delegates == 3 ? 0 : 1;
}
