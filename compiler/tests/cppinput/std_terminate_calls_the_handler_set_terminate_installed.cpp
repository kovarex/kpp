// std::terminate calls the handler std::set_terminate installed (which ends the program here, with 0), as C++'s does.
#include <cstdlib>
#include <exception>

void finish() { std::exit(0); }

int main() {
  std::set_terminate(finish);
  std::terminate();
}
