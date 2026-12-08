/* A static's tentative definition, one without an initializer, that the file defines again after it with one: OpenSSL's
   provider_core.c `static const OSSL_DISPATCH *core_dispatch;`, commented "Define further down", and its `static const
   OSSL_DISPATCH *core_dispatch = core_dispatch_;` after the table. C takes the two as one definition; kpp's top-level
   names need no declaration before their uses, and two were "declared twice" (until 2026-12-08). The tentative one
   goes. */
typedef struct
{
  int id;
} DISPATCH;

static const DISPATCH *core_dispatch; /* (defined further down) */

static int first_id(void)
{
  return core_dispatch->id;
}

static const DISPATCH table[] = {{42}};
static const DISPATCH *core_dispatch = table;

int main(void)
{
  return first_id() == 42 ? 0 : 1;
}
