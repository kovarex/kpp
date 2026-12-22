#include <stdarg.h>
#include <stdlib.h>
#include "tap.h"

struct list_st { const void *items[8]; int count; };

int tap_count;
static int errors, errorLine;
static const char *errorFunction = "";

LIST *list_new(void) { return (LIST *)calloc(1, sizeof(LIST)); }
int list_push(LIST *list, const void *item) { list->items[list->count++] = item; return list->count; }
int list_num(const LIST *list) { return list->count; }
void *list_value(const LIST *list, int at) { return (void *)list->items[at]; }
void list_free(LIST *list) { free(list); }

TAP *tap_new(void) { ++TAP_total(); return (TAP *)calloc(1, sizeof(TAP)); }
void tap_free(TAP *tap) { free(tap); }

long tap_ctrl(TAP *tap, int command, long number, void *data)
{
  switch (command) {
  case TAP_CTRL_FLUSH:
    return ++tap->flushes;
  case TAP_CTRL_NAME:
    strcpy(tap->name, (const char *)data);
    return 1;
  case TAP_CTRL_LIMIT:
    tap->limit = number;
    return number;
  }
  return 0;
}

long tap_callback_ctrl(TAP *tap, int command, tap_plain_cb callback)
{
  tap->callback = callback;
  return command == TAP_CTRL_CALLBACK ? ((tap_cb)callback)(tap->name) : 0;
}

int (tap_get_size)(const TAP *tap) { return (int)strlen(tap->name); }
const char *tap_get_name(const TAP *tap) { return tap->name; }
uint64_t tap_set_options(TAP *tap, uint64_t options) { return tap->options |= options; }

void *tap_malloc(size_t size, const char *file, int line)
{
  errorLine = line;
  return file[0] ? malloc(size) : NULL;
}

void tap_release(void *memory, const char *file, int line)
{
  errorLine = line;
  if (file[0])
    free(memory);
}

void tap_error_new(void) { ++errors; }

void tap_error_at(const char *file, int line, const char *function)
{
  errorLine = file[0] ? line : 0;
  errorFunction = function;
}

void tap_error_set(int library, int reason, const char *format, ...)
{
  errors += library * 100 + reason * 10 + (format != NULL);
}

int tap_error_line(void) { return errorLine; }
const char *tap_error_function(void) { return errorFunction; }
int tap_errors(void) { return errors; }
