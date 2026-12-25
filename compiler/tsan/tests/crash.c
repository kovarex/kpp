// Jumps to an address in the shadow memory, where nothing can run, or with an argument to null: the program crashes as it does
// without the runtime.
int main(int count, char** arguments)
{
  (void)arguments;
  void (*volatile function)(void) = (void (*)(void))(count > 1 ? 0 : 0x123400000000);
  function();
  return 0;
}
