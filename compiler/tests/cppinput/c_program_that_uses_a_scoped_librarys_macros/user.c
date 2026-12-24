/* A C program with a scoped library's macros, which its kpp calls as functions of the library's scope: their values and
   statements, the objects that some of them are, and arguments that C's text and a function's parameter have alike. */
#include <string.h>
#include <tap.h>

#define USER_LIMIT(tap) TAP_set_limit(tap, 2 + 1)

static int calls;
static int counted(void) { return ++calls; }
static int length_of(const char *text) { return (int)strlen(text); }

static int flush_all(TAP *tap, int quietly)
{
  if (quietly)
    TAP_load_strings();
  else
    TAP_reset(tap);
  TAP_twice(tap);
  return TAP_flush(tap);
}

int main(void)
{
  TAP *tap = tap_new();
  TAP_NAME name = {TAP_KIND_HOT, "hot"}, copy;
  const char *text;
  int count = 1;
  void *memory = TAP_malloc(4);
  TAP_release(memory);
  if (!TAP_kind_is_hot(&name) || TAP_OP_BIT((count + count)) != 4 || sizeof(TAP_VERSION) != 8)
    return 1;
  if (TAP_flush(tap) != 1 || TAP_set_name(tap, "faucet") != 1 || !TAP_is_named(tap, "faucet") || TAP_length(tap) != 6)
    return 2;
  TAP_get0_name(tap, &text);
  if (strcmp(text, "faucet") != 0 || TAP_set_callback(tap, length_of) != 6)
    return 3;
  if (TAP_set_limit(tap, count++) != 1 || count != 2 || TAP_set_limit(tap, counted()) != 1 || calls != 1 || USER_LIMIT(tap) != 3)
    return 4;
  TAP_kind(&name) = 5;
  if (count == 2)
    TAP_text(&name)[0] = 'l';
  TAP_total() += 2;
  if (name.kind != 5 || tap_count != 3 || flush_all(tap, 0) != 5 || flush_all(tap, 1) != 8)
    return 5;
  TAP_copy_name(copy, name);
  if (TAP_step(count) != 3 || count != 3 || strcmp(TAP_label(copy), "lot") != 0 || TAP_label_size(copy) != 8)
    return 6;
  TAP_raise(1, 2);
  if (tap_errors() != 121 || strcmp(tap_error_function(), "main") != 0)
    return 7;
  TAP_clear(tap);
  TAP_trace(tap);
  count = TAP_length(tap);
  tap_free(tap);
  return count;
}
