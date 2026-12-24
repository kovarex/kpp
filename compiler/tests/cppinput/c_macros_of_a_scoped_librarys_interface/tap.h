#ifndef TAP_H
#define TAP_H
#include "types.h"

/* Words of declarations, no values */
#define TAP_API extern
#define TAP_DEPRECATED(since) __attribute__((deprecated("since " since)))
#define TAP_DEPRECATED_IN_2 TAP_DEPRECATED("2.0")
#define TAP_NOTHING

/* Options, each a bit that a macro makes */
#define TAP_OP_BIT(n) ((uint64_t)1 << (uint64_t)n)
#define TAP_OP_SLOW TAP_OP_BIT(1)
#define TAP_OP_WIDE TAP_OP_BIT(36)
#define TAP_OP_ALL (TAP_OP_SLOW | TAP_OP_WIDE)

#define TAP_CTRL_FLUSH 11 /* the first of them,
                             a comment of two lines */
#define TAP_CTRL_NAME 12
#define TAP_CTRL_CALLBACK 13
#define TAP_CTRL_LIMIT 14
#define TAP_VERSION_STR "3.5"
#define TAP_VERSION_TEXT "tap " TAP_VERSION_STR
#define TAP_VERSION TAP_VERSION_TEXT
#define TAP_DEFAULT_LIMIT 40L

struct tap_st {
  char name[16];
  long limit;
  int flushes;
  uint64_t options;
  tap_plain_cb callback;
  const TAP_NAME *shown;
};
extern int tap_count;

TAP_API TAP *tap_new(void);
void tap_free(TAP *tap);
long tap_ctrl(TAP *tap, int command, long number, void *data);
long tap_callback_ctrl(TAP *tap, int command, tap_plain_cb callback);
int tap_get_size(const TAP *tap);
const char *tap_get_name(const TAP *tap);
uint64_t tap_set_options(TAP *tap, uint64_t options);
void *tap_malloc(size_t size, const char *file, int line);
void tap_release(void *memory, const char *file, int line);
void tap_error_new(void);
void tap_error_at(const char *file, int line, const char *function);
void tap_error_set(int library, int reason, const char *format, ...);
int tap_error_line(void);
const char *tap_error_function(void);
int tap_errors(void);

/* Calls of the control function */
#define TAP_flush(tap) (int)tap_ctrl(tap, TAP_CTRL_FLUSH, 0, NULL)
#define TAP_set_name(tap, name) tap_ctrl(tap, TAP_CTRL_NAME, 0, (void *)name)
#define TAP_set_callback(tap, cb) tap_callback_ctrl(tap, TAP_CTRL_CALLBACK, (void (*)(void))cb)
#define TAP_get0_name(tap, name) (*(name) = (1 ? tap_get_name(tap) : (const char *)NULL))
#define TAP_set_limit(tap, limit) \
  tap_ctrl((tap), TAP_CTRL_LIMIT, (limit), NULL)
#define TAP_apply(cb, a, b) ((cb)((a), (b)))
#define TAP_size tap_get_size
#define TAP_flush_all TAP_flush
#define TAP_length(tap) TAP_size(tap)
#define TAP_is_named(tap, name) (strcmp(tap_get_name(tap), name) == 0)

/* The place of the use */
#define TAP_FILE __FILE__
#define TAP_LINE __LINE__
#define TAP_FUNC __func__
#define TAP_malloc(size) tap_malloc(size, TAP_FILE, TAP_LINE)
#define TAP_release(memory) tap_release(memory, TAP_FILE, TAP_LINE)
#define TAP_raise(library, reason) TAP_raise_data((library), (reason), NULL)
#define TAP_raise_data \
  (tap_error_new(), \
   tap_error_at(TAP_FILE, TAP_LINE, TAP_FUNC), \
   tap_error_set)

/* Statements */
#define TAP_load_strings() while (0) continue
#define TAP_reset(tap) do { tap_ctrl(tap, TAP_CTRL_LIMIT, TAP_DEFAULT_LIMIT, NULL); tap_ctrl(tap, TAP_CTRL_FLUSH, 0, NULL); } while (0)
#define TAP_clear(tap) tap_ctrl(tap, TAP_CTRL_NAME, 0, (void *)"");
#define TAP_trace(tap) ((void)0)
#define TAP_unlock(callback)
#define TAP_twice(tap) TAP_flush(tap), TAP_flush(tap)

/* Objects, which the use may write or take the address of */
#define TAP_kind(name) ((name)->kind)
#define TAP_text(name) ((name)->label)
#define TAP_shown(tap) (*(tap)->shown)
#define TAP_total() (tap_count)
#define TAP_same(x) (x)

/* What needs the argument itself */
#define TAP_step(count) (++(count))
#define TAP_label(named) ((named).label)
#define TAP_label_size(named) sizeof((named).label)
#define TAP_copy_name(to, from) memcpy(&(to), &(from), sizeof(to))
#define TAP_remember(place, new) ((place)->kind = (new))

/* A macro beside its function: the function stands */
#define tap_get_size(tap) (tap_get_size)(tap)

/* What kpp has no name for: the report says why */
#define TAP_GONE(tap) tap_get_size(tap)
#undef TAP_GONE
#define TAP_OP_BARE TAP_OP_SLOW | TAP_OP_WIDE
#define TAP_new_limited(limit) tap_new_limited(limit)
#define TAP_member(named, field) ((named)->field)
#define TAP_new_of(type) ((type *)tap_malloc(sizeof(type), "", 0))
#define TAP_cast(type, value) ((type)(value))
#define TAP_most_of(type) (1024 / sizeof(type))
#define TAP_assert(e) ((e) ? (void)0 : tap_error_at(#e, __LINE__, ""))
#define TAP_NAME_INIT { 0, "" }
#define TAP_NUMBERS 1L,2L,840L
#define TAP_return_if(e) if (e) return 0
#define TAP_captured(tap) tap_ctrl(tap, commandOfTheUse, 0, NULL)
#define TAP_log(...) tap_error_set(0, 0, __VA_ARGS__)
#define TAP_current tap_errors()
#define TAP_plus(a, b) a + b
#endif
