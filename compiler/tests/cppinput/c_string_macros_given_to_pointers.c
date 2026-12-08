/* A macro whose text is a string literal, given to a void* or a char*: OpenSSL gives core_names.h's `#define
   OSSL_DIGEST_NAME_SHA1 "SHA1"` to an OSSL_ITEM's `void *ptr`, `{ NID_sha1, OSSL_DIGEST_NAME_SHA1 }`, and rand_lib.c
   `OPENSSL_MSTR(OPENSSL_DEFAULT_SEED_SRC)`, a string the macro's `#x` makes, to a char*. kpp types a literal const
   char[N] as C++ does, where C's char[N] converts to both, so it takes them with a cast, which the conversion wrote for
   a literal and not for a macro of one (until 2026-12-08). A macro of a string, in parentheses or not, of a macro of one,
   of one that makes one with `#`, or of __FILE__. */
#define NAME_EXPLICIT "explicit"
#define NAME_PAREN ("paren")
#define NAME_TWO "two" "parts"
#define NAME_ALIAS NAME_EXPLICIT
#define MSTR_HELPER(x) #x
#define MSTR(x) MSTR_HELPER(x)
#define SEED_SRC seed-src
#define MY_FILE __FILE__

typedef struct
{
  unsigned int id;
  void *ptr;
} ITEM;

static const ITEM items[] = {{1, NAME_EXPLICIT}, {2, NAME_PAREN}, {3, NAME_TWO}, {4, NAME_ALIAS}};

static int take(void *u, char *s)
{
  return ((char *)u)[0] == s[0];
}

static char *seed_name(int which)
{
  char *name = which ? MSTR(SEED_SRC) : NAME_EXPLICIT;
  return name;
}

static char *file_name(void)
{
  char *f = MY_FILE;
  return f;
}

int main(void)
{
  void *p = NAME_EXPLICIT;
  char *label = NAME_TWO;
  return !take(NAME_EXPLICIT, NAME_PAREN) && ((char *)items[3].ptr)[0] == 'e' && ((char *)p)[1] == 'x' &&
         label[3] == 'p' && seed_name(1)[0] == 's' && seed_name(0)[0] == 'e' && file_name()[0] == 'c' ? 0 : 1;
}
