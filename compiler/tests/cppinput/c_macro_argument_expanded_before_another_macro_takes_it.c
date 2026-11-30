/* A macro's argument that its body passes on to another macro, which stringizes or pastes it: C puts the argument in
   with its macros expanded (C11 6.10.3.1), so `STR(VERSION)` through `#define STR(x) STR2(x)` is "3", and SDL_mixer's
   loader pastes `LoadModule_##MIX_LOADER_MODULE` through such a macro into LoadModule_opus. The conversion put in
   the argument as it is spelled: "VERSION", a silent wrong string, and LoadModule_MIX_LOADER_MODULE. An argument
   that the macro naming it stringizes or pastes itself is its spelling, as in C, and a macro's own name inside its
   expansion is not expanded again. */
#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define STR2(x) #x
#define STR(x) STR2(x)
#define MODULE widget
#define VERSION 3
#define NESTED MODULE
#define PAIR(a, b) a-b
#define SELF SELF

static int load_widget(void)
{
  return 7;
}

static int load_MODULE(void)
{
  return 1;
}

static int same(const char* a, const char* b)
{
  while (*a != 0 && *a == *b)
  {
    ++a;
    ++b;
  }
  return *a == *b;
}

int main(void)
{
  if (!same(STR(VERSION), "3") || !same(STR(MODULE), "widget") || !same(STR(NESTED), "widget"))
    return 1;
  if (!same(STR2(VERSION), "VERSION") || !same(STR(PAIR(1, VERSION)), "1-3") || !same(STR(SELF), "SELF"))
    return 2;
  if (CAT(load_, MODULE)() != 7 || CAT2(load_, MODULE)() != 1)
    return 3;
  return 0;
}
