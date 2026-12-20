// cppinput: a function defined `extern "C"` in an anonymous namespace (OpenEXR's signal handler catchSigFpe) is its
// file's own, written private without its `extern "C"`, which no private declaration has
extern "C" typedef int (*Handler)(int);

namespace
{

int calls = 0;

extern "C" int
handle(int signal)
{
  ++calls;
  return signal * 2;
}

extern "C" int handleTwice(int signal) { return handle(handle(signal)); }

}

int run(Handler handler, int signal) { return handler(signal); }

int main()
{
  return run(handle, 2) + run(&handleTwice, 1) + calls == 11 ? 0 : 1;
}
