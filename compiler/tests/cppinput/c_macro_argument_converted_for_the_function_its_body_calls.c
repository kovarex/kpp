/* A function-like macro's argument converted for the function its body gives it to: OpenSSL's x509_vfy.c gives its
   void* other_ctx to safestack.h's `#define sk_X509_num(sk) OPENSSL_sk_num(ossl_check_const_X509_sk_type(sk))`, whose
   function takes a `const STACK_OF(X509) *`. C converts the argument there as on assignment; kpp takes it with a cast,
   which the conversion writes on the use's argument, through the macros the body calls too (until 2026-12-08 the void*
   went to the function without one). Not a parameter the body uses otherwise as well (`sizeof(p)`, `p->x`, `#p`),
   which the cast would change. */
typedef struct stack_st
{
  int num;
} STACK;

static int stack_num(const STACK *sk)
{
  return sk->num;
}

static const STACK *check_stack(const STACK *sk)
{
  return sk;
}

#define sk_num(sk) stack_num(check_stack(sk))
#define sk_num_plus(sk, n) (sk_num(sk) + (n))

static int count_items(void *other)
{
  return sk_num(other) + sk_num_plus(other, 1);
}

int main(void)
{
  STACK s = {3};
  return count_items(&s) == 7 ? 0 : 1;
}
