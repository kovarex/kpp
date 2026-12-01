/* For interop/c_macro_constant_with_a_string_in_sizeof.kpp: object-like macros whose body has a string literal inside a
   sizeof, a number (wininet.h's `#define INTERNET_MAX_URL_LENGTH (INTERNET_MAX_SCHEME_LENGTH + sizeof("://") +
   INTERNET_MAX_PATH_LENGTH)`), beside ones that are a string literal, in parentheses or not. */
#define SS_MAX_SCHEME_LENGTH 32
#define SS_MAX_PATH_LENGTH 2048
#define SS_MAX_URL_LENGTH (SS_MAX_SCHEME_LENGTH + sizeof("://") + SS_MAX_PATH_LENGTH)
#define SS_LENGTH (sizeof("abc") - 1)
#define SS_TEXT "abc"
#define SS_PARENTHESISED ("abc")
