// A default argument that goes from the declaration to the definition is written as the code's tokens are, the
// converter's known macros among them: NULL is nullptr (imgui.h's `const char* text_end = NULL`, carried to
// imgui.cpp's definitions, stayed NULL, C's `((void*)0)`, which converts to no other pointer in kpp).
#include <stddef.h>

int length(const char* text, const char* end = NULL, int cap = -1);

int length(const char* text, const char* end, int cap)
{
  int n = 0;
  while (end ? text + n < end : text[n] != 0)
    ++n;
  return cap >= 0 && n > cap ? cap : n;
}

int main()
{
  const char* text = "imgui";
  if (length(text) != 5 || length(text, text + 2) != 2 || length(text, NULL, 3) != 3)
    return 1;
  return 0;
}
