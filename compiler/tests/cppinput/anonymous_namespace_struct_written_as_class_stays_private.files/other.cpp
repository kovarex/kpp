namespace {

struct Handler {
  virtual int handle(int x) { return x + 2; }
  virtual ~Handler() {}
};

}  // namespace

int OtherHandle(int x) {
  Handler handler;
  return handler.handle(x);
}
