/* For interop/c_macro_alias_of_a_variable.kpp: object-like macros that name a variable the header declares, a function
   pointer that the library sets when it is first called through (libepoxy's `#define glBindBuffer epoxy_glBindBuffer`,
   its `extern void (*epoxy_glBindBuffer)(GLenum, GLuint);`) and an int, and a tag the header only declares; and for
   interop/c_macro_of_an_internal_variable_is_error.kpp, a macro of an implementation's internal variable (macOS's and
   FreeBSD's `#define stdin __stdinp`). */
struct SpecLater;
extern int specCalls;
extern int specFirst, specSecond;
extern int (*specResolve)(int);
#define SPEC_CALLS specCalls
#define SPEC_SECOND specSecond
#define specTwice specResolve
extern int __specHidden;
#define SPEC_HIDDEN __specHidden
