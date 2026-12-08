/* A function-like macro's use beside a string's literal, `"drivers (" OPENSSL_MSTR(DEVCRYPTO_REQUIRE_ACCELERATED)
   "=use only accelerated drivers, "`: its expansion is literals, which the literals around it concatenate (OpenSSL's
   e_devcrypto.c describes a control command so; OPENSSL_MSTR stringizes its argument's expansion). The parse of the
   conversion ended the literal before the macro's name, "expected '}' to close initializer", until 2026-12-08; after
   a macro's name too (`PREFIX "to " STR(HIGH)`). */
#include <string.h>

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)
#define LOW 0
#define HIGH 2
#define DEFAULT HIGH
#define PREFIX "from "

struct command
{
  int number;
  const char *help;
};

static const struct command commands[] = {
  {1, "from " STR(LOW) " to " STR(HIGH) " [default=" STR(DEFAULT) "]"},
  {2, PREFIX "to " STR(HIGH)},
};

int main(void)
{
  if (strcmp(commands[0].help, "from 0 to 2 [default=2]") != 0)
    return 1;
  if (strcmp(commands[1].help, "from to 2") != 0)
    return 2;
  return 0;
}
