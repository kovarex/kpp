// cppinput: a program's #if that asks its build's compiler a feature test's query, of a test its system headers file
// says the compiler defines (`feature __has_cpp_attribute`), whose answer the file does not list is an error: the
// converter does not know which branch the build takes (0's, this #else, where clang answers 201907L).
#if __has_cpp_attribute(nodiscard)
int attributed() { return 1; }
#else
int attributed() { return 0; }
#endif

int main() { return attributed() == 1 ? 0 : 1; }
