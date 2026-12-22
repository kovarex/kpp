// cppinput: an object whose parentheses hold macros of values, two string macros side by side among them, is no function
// with a parameter of a type and a name: Blender's blenlib tests write `StringRef ref(SUPERSCRIPT_2 SUPERSCRIPT_2);`. In
// a function and at namespace scope, where such an object that nothing names was dropped without a word.
#include <cstdio>
#include <string>

#define PLUGIN_ID 7
#define PREFIX "pre"
#define SUFFIX "fix"
#define NAME PREFIX
#define LIMIT (3 + 4)
#define NUMBER int

static int registered = 0;
static std::string names;

struct Registrar
{
  explicit Registrar(const char* name, int id = 1)
  {
    names += name;
    names += ' ';
    registered += id;
  }
};

static Registrar joined(PREFIX SUFFIX);
static Registrar joinedWithId(NAME SUFFIX, PLUGIN_ID);
static Registrar withSum(NAME, LIMIT);
int twice(NUMBER);

int main()
{
  Registrar local(PREFIX SUFFIX);
  std::string text(SUFFIX PREFIX);
  printf("%d %s%s %d\n", registered, names.c_str(), text.c_str(), twice(LIMIT));
  return 0;
}

int twice(NUMBER value) { return value * 2; }
