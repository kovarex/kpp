/* The use's file, line and function, where a macro reports them: clang's and GCC's __FILE_NAME__ (the file's name
   without its directory, SDL3's SDL_FILE, which each SDL_assert reports) as __FILE__ is, and __LINE__ and __func__
   through a function-like macro that the body of a macro without parameters calls (SDL_gpu.c's CHECK_COMMAND_BUFFER,
   whose body calls SDL_assert_release). The converter wrote __FILE_NAME__ as it is, a name nothing declares, and such
   a body out without the use's line and function. */
#include <stdio.h>
#include <string.h>

#define FILE_OF_USE __FILE_NAME__
#define REPORT(what) report(what, __func__, FILE_OF_USE, __LINE__)
#define CHECK_POSITIVE \
  if (value < 0)       \
  {                    \
    REPORT("negative"); \
    return 1;          \
  }

static const char *lastFunction = "";
static int lastLine = 0;

static void report(const char *what, const char *function, const char *file, int line)
{
  printf("%s %s %s %d\n", what, function, file, line);
  lastFunction = function;
  lastLine = strcmp(file, "c_file_name_and_line_of_the_use.c") == 0 ? line : -1;
}

static int check(int value)
{
  CHECK_POSITIVE
  return 0;
}

int main(void)
{
  REPORT("direct");
  if (lastLine != 36 || strcmp(lastFunction, "main") != 0)
    return 1;
  if (check(-1) != 1 || lastLine != 30 || strcmp(lastFunction, "check") != 0)
    return 2;
  return check(1);
}
