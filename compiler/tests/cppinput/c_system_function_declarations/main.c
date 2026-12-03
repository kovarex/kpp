/* What C converts where kpp asks for a cast, in calls the converter types by a declaration its files do not have: a
   system function's, as kpp's C import declares it (system-macros-PLATFORM.txt's `declare` lines, which
   system-macros.py writes for the functions the library calls): a void* argument given to its object pointer parameter
   (curl's `fseek(data->state.in, 0, SEEK_SET)` of a void* in, OpenSSL's `SSL_SESSION_free(ptr)` and its ENGINE calls),
   and its void* result given to an object pointer (OpenSSL's X509_get_ext_d2i), also through a system macro whose body
   is its call (OPENSSL_malloc's CRYPTO_malloc; here a made-up copy_until of memccpy's, glibc's on Linux only). And
   through the library's own macro whose body is a call: of its function (curl's `#define memrchr(x,y,z)
   Curl_memrchr((x),(y),(z))`) or its variable of a function pointer type (curl's `#define malloc(size)
   Curl_cmalloc(size)`). A pointer to const given to a pointer to non-const (OpenSSL 3's EVP_PKEY_get0_RSA returns a
   `const RSA *`, which curl gives its `RSA *rsa`: C converts it, warning of the const it drops), and a void* given to a
   variable whose type a macro spells (curl's `#define curl_thread_t pthread_t *`). Each was a kpp error (12 in curl):
   kpp, as C++, converts none of them without a cast. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct item
{
  int value;
};

static void *last_of(const void *s, int c, size_t n)
{
  const unsigned char *p = (const unsigned char *)s + n;
  while (p != (const unsigned char *)s)
    if (*--p == (unsigned char)c)
      return (void *)p;
  return NULL;
}

static void *(*allocate)(size_t) = malloc;

#define memlast(s, c, n) last_of((s), (c), (n))
#define lib_malloc(size) allocate(size)
#define item_handle struct item *

static const struct item *first_of(const struct item *items)
{
  return &items[0];
}

int main(void)
{
  struct item items[2] = {{1}, {2}};
  void *none = NULL;
  const char *text = "a.b.c";
  const char *dot = memlast(text, '.', strlen(text));
  int *numbers = lib_malloc(2 * sizeof(int));
  item_handle handle = lib_malloc(sizeof(struct item));
  struct item *first = first_of(items);
  if (fflush(none) != 0 || dot != text + 3 || !numbers || !handle || first->value != 1)
    return 1;
  first->value = 3;
#if defined(__linux__)
  {
    char copy[8];
    char *end = copy_until(copy, "ab.cd", '.', sizeof copy);
    if (end != copy + 3 || copy[2] != '.')
      return 2;
  }
#endif
  free(numbers);
  free(handle);
  return items[0].value == 3 ? 0 : 3;
}
