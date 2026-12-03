/* A string literal given to a pointer to char that is not const: C types the literal char[N], whose characters the
   program must not change but may point to as a `char *`, which SDL3 does for a default or a name it keeps: `char
   *title = window->title ? window->title : "";`, `info.path = "nintendo_joycons_combined";`, X11's `atom_names[1] =
   "_XSETTINGS_SETTINGS";`, and arguments through its pointers to Xlib's functions. kpp types the literal as C++
   does, const char[N] ("a pointer (const char*) does not convert to char* without a cast"). */
#include <string.h>

struct info
{
  char *path;
};

static int length(char *text)
{
  return (int)strlen(text);
}

static int (*measure)(char *text) = length;

int main(void)
{
  struct info info;
  char *names[2];
  char *missing = NULL;
  char *empty = "";
  char *title = missing ? missing : "untitled";
  info.path = "combined";
  names[1] = "settings";
  return strlen(empty) == 0 && length(title) == 8 && strcmp(info.path, "combined") == 0 && measure(names[1]) == 8 &&
         measure("four") == 4 ? 0 : 1;
}
