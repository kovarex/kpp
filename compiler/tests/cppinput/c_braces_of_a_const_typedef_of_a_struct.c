/* Braces of a struct through a const typedef, or a typedef of a const struct, as of the struct: OpenSSL's `static const
   OSSL_ITEM map[] = { { 1, "explicit" } };`, whose OSSL_ITEM is `typedef struct ossl_item_st { unsigned int id; void
   *ptr; } OSSL_ITEM;`, gives a string to the void* ptr, which kpp takes with a cast. The converter's type of the braces
   lost its const and stayed the typedef, so it followed no member, and the string went to the void* without a cast
   (until 2026-12-08: "a pointer (const char*) does not convert to void* without a cast"). */
typedef struct item_st
{
  unsigned int id;
  void *ptr;
} ITEM;

typedef const ITEM CITEM;
typedef const char *name_t;

static const ITEM map[] = {{1, "explicit"}, {2, "named"}};
static CITEM other[] = {{3, "other"}};

static int first(const name_t n)
{
  return n[0];
}

int main(void)
{
  const name_t n = "named";
  return map[1].id == 2 && ((const char *)map[1].ptr)[0] == first(n) && other[0].id == 3 ? 0 : 1;
}
