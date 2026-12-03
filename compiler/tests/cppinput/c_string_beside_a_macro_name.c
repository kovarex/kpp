/* A string's literal right before a macro's name, `"member='"NAME"'"`: C has no literal suffixes, so the name is a
   token of its own, the macro, whose string the literal concatenates (SDL3's SDL_system_theme.c builds its D-Bus match
   rule so). kpp's lexer reads C++'s ud-suffix there, one token, which the conversion wrote as it stood and kpp read as
   the literal's suffix: SDL3's rule was `type='signal', interface='',member='', arg0='',arg1=''`, silently, until
   2026-12-03. */
#include <string.h>

#define NAME "SettingChanged"
#define KIND "signal"

static const char *rule = "type='"KIND"', member='"NAME"'";

int main(void)
{
  if (strcmp(rule, "type='signal', member='SettingChanged'") != 0)
    return 1;
  if (strlen("x"NAME) != 15)
    return 2;
  return 0;
}
