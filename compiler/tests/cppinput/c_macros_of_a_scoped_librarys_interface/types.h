/* A scoped library's interface header whose macros name what its other files declare, as OpenSSL's types.h and safestack.h
   do: each is a function, a constant or a type of the library's scope, of the text that C's preprocessor makes of it. */
#ifndef TAP_TYPES_H
#define TAP_TYPES_H
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct tap_st TAP;
typedef int (*tap_cb)(const char *);
typedef void (*tap_plain_cb)(void);
typedef struct list_st LIST;

/* Macros between a type's members are its users' too, and may name one another */
typedef struct tap_name_st {
#define TAP_KIND_COLD 1
#define TAP_KIND_HOT (TAP_KIND_COLD << TAP_KIND_SHIFT)
  int kind;
#define TAP_KIND_SHIFT 2
#define TAP_KIND_UNIT "bar"
#define TAP_kind_is_hot(name) (((name)->kind & TAP_KIND_HOT) != 0)
  char label[8];
} TAP_NAME; /* a name,
               with its kind */
enum tap_state {
#define TAP_FIRST_STATE TAP_CLOSED
  TAP_CLOSED = 3,
  TAP_OPEN
};
#define TAP_ERROR_FLAG ((unsigned int)INT_MAX + 1)
#define TAP_LETTER 'T'
#define TAP_NAME_SIZE (sizeof(TAP_NAME))
#define tap_ssize_t ptrdiff_t
#define TAP_LIST LIST
#define TAP_NAMED struct tap_name_st

LIST *list_new(void);
int list_push(LIST *list, const void *item);
int list_num(const LIST *list);
void *list_value(const LIST *list, int at);
void list_free(LIST *list);

/* The typed lists: a macro defines the functions that check a type, others call the untyped functions through them */
#define LIST_OF(type) struct list_st_##type
#define DEFINE_LIST_OF(type) \
  LIST_OF(type); \
  static inline const type *check_##type##_type(const type *item) { return item; } \
  static inline LIST *check_##type##_list(LIST_OF(type) *list) { return (LIST *)list; } \
  static inline const LIST *check_const_##type##_list(const LIST_OF(type) *list) { return (const LIST *)list; }

DEFINE_LIST_OF(TAP_NAME)
#define list_TAP_NAME_new() ((LIST_OF(TAP_NAME) *)list_new())
#define list_TAP_NAME_num(list) list_num(check_const_TAP_NAME_list(list))
#define list_TAP_NAME_value(list, at) ((TAP_NAME *)list_value(check_const_TAP_NAME_list(list), (at)))
#define list_TAP_NAME_push(list, item) list_push(check_TAP_NAME_list(list), check_TAP_NAME_type(item))
#define list_TAP_NAME_free(list) list_free(check_TAP_NAME_list(list))
#define LIST_num list_num
#endif
