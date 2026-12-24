// The most vexing parse: C++ reads `Guard guard(Lock(mutex));` in a body as the declaration of a function guard with a
// parameter `Lock mutex`, and makes no object; kpp reads an object there (design.md 22). Each is an error of the
// conversion, at its line, never an object the C++ program did not make.
int made = 0;
struct Lock { int value; explicit Lock(int v) : value(v) {} };
struct Guard { explicit Guard(Lock) { ++made; } Guard(Lock, int) { ++made; } };
typedef Lock Alias;

int variable() { int mutex = 5; Guard first(Lock(mutex)); return made; }
int throughAlias() { int mutex = 5; Guard second(Alias(mutex)); return made; }
int converted() { double x = 5; int third(int(x)); return 1; }
int bounds() { int x[3] = {1, 2, 3}; Guard fourth(Lock(x[2])); return made; }
template <typename T> int ofATemplate() { int mutex = 5; Guard fifth(T(mutex)); return made; }
int nested() { int mutex = 5; Guard sixth(Lock(Lock(mutex))); return made; }

int main() { return variable() + throughAlias() + converted() + bounds() + ofATemplate<Lock>() + nested() - 1; }
