typedef int free_key_fn(void *);

static int rsa_release(void *key)
{
  return *(int *)key + 2;
}

int msblob_free(void)
{
  int key = 5;
  free_key_fn *f = rsa_release;
  return f(&key);
}
