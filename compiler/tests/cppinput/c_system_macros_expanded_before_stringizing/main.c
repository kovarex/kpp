/* A system header's object-like macro in an argument that a library's macro passes on to one that stringizes it:
   SDL3's `SDL_assert_release(viewport != NULL)`, whose SDL_assert_release(condition) is
   SDL_enabled_assert(condition), which keeps `#condition` as the message of a failed assertion. C expands the argument
   before it puts it in, where the macro does not stringize it itself (C11 6.10.3.1), NULL there too: the message is
   "viewport != ((void*)0)" with clang's stddef.h, and "viewport != ((void *)0)" with the UCRT's. The conversion
   expands there the system headers' macros that the library's system-macros-PLATFORM.txt lists (the case's overrides,
   cut to what it asks). It kept their names as written: "viewport != NULL". */
#include <stddef.h>
#include <errno.h>
#include <string.h>

#define ENABLED_ASSERT(condition, message) \
  do                                       \
  {                                        \
    if (!(condition))                      \
      return 1;                            \
    message = #condition;                  \
  } while (0)
#define RELEASE_ASSERT(condition, message) ENABLED_ASSERT(condition, message)

static int check(const int *pointer, int error, const char **pointerMessage, const char **errorMessage)
{
  RELEASE_ASSERT(pointer != NULL, *pointerMessage);
  RELEASE_ASSERT(error == EINVAL, *errorMessage);
  return 0;
}

int main(void)
{
  int value = 0;
  const char *pointerMessage = "", *errorMessage = "";
  if (check(&value, EINVAL, &pointerMessage, &errorMessage) != 0)
    return 1;
#if defined(_WIN32)
  if (strcmp(pointerMessage, "pointer != ((void *)0)") != 0)
    return 2;
#else
  if (strcmp(pointerMessage, "pointer != ((void*)0)") != 0)
    return 2;
#endif
  return strcmp(errorMessage, "error == 22") == 0 ? 0 : 3;
}
