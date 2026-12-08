/* (an alias of a function type that msblob.c declares too, named in macros' expansions: decode_der2key.c's `#define
   dh_free (free_key_fn *)DH_free`, which its MAKE_DECODER's expansion names, `name##_free`, and a use of dh_free) */
typedef int free_key_fn(void *);

static int dh_release(void *key)
{
  return *(int *)key + 1;
}

#define dh_free (free_key_fn *)dh_release
#define MAKE_DECODER(name)                                                                                              \
  static free_key_fn *name##_freer(void)                                                                                \
  {                                                                                                                     \
    return name##_free;                                                                                                 \
  }

MAKE_DECODER(dh)

int der_free(void)
{
  int key = 4;
  free_key_fn *f = dh_free;
  return dh_freer()(&key) + f(&key);
}
