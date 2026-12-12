// A struct of an anonymous namespace that the conversion writes as a class (it has a virtual function) is its file's,
// as the namespace's other names are: another file's struct of its name does not clash with it. The struct's rewrite
// to `class` dropped the `private` before it until 2026-12-12, and the class was the program's (Blender's libmv:
// frame_accessor.cc's LibmvFrameAccessor, which derives from what a using-declaration of the namespace names).
namespace {

struct Handler {
  virtual int handle(int x) { return x + 1; }
  virtual ~Handler() {}
};

struct Plain {
  int value = 2;
};

}  // namespace

int OtherHandle(int x);

int main() {
  Handler handler;
  Plain plain;
  return handler.handle(1) + plain.value + OtherHandle(1) == 2 + 2 + 3 ? 0 : 1;
}
