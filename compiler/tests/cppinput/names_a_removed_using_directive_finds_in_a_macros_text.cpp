// cppinput: a source file's using-directive in a namespace's block goes (kpp has no translation units), and the names
// it finds are written qualified also in the text of a macro written out at a use after it: a function-like macro's
// `new Source(...)`, an object macro's `Source("none", 0)`. A name the macro's text declares itself stays its own (the
// local `made`, beside gpu's made). Blender's gpu_shader_dependency.cc says `using namespace blender::gpu;` in namespace
// blender, and its SHADER_SOURCE's `new GPUSource(...)` stayed bare in each of the 765 uses its source lists make,
// "not declared" in kpp's check of Blender's conversion.
namespace blender {
namespace gpu {

struct Source
{
  const char *name;
  int length;
  Source(const char *name, int length) : name(name), length(length) {}
};

int made = 100;

}  // namespace gpu

using namespace blender::gpu;

static Source *first = nullptr;

#define NO_SOURCE Source("none", 0)

#define SOURCE(text) \
  { \
    Source *made = new Source(#text, sizeof(#text) - 1); \
    total += made->length; \
    if (first == nullptr) \
      first = made; \
    else \
      delete made; \
  }

int add_sources()
{
  int total = 0;
  SOURCE(alpha)
  SOURCE(beta)
  Source none = NO_SOURCE;
  return total + none.length + made;
}

#undef SOURCE

}  // namespace blender

int main()
{
  int total = blender::add_sources();
  bool kept = blender::first != nullptr && blender::first->length == 5;
  delete blender::first;
  return total == 109 && kept ? 0 : 1;
}
