/* A .c file's static function named as a function that a header declares, which the file does not read: OpenSSL's
   ml_kem.c `static uint16_t reduce_once(uint16_t x)`, and ml_dsa_local.h's `static inline uint32_t reduce_once(uint32_t
   x)`, which ml_dsa's files include. C compiles each in its own translation units; kpp found both for ml_kem.c's calls,
   the file's private function and the header's, which is global ("ambiguous", until 2026-12-08). The file's function
   gets its file's name after it, reduce_onceOfkem. A header that the file reads declares the file's own function, as
   own.h declares own.c's static own_helper. */
int dsa_reduce(unsigned int x);
int kem_reduce(unsigned short x);
int own_twice(int x);

int main(void)
{
  return dsa_reduce(9) == 2 && kem_reduce(6) == 2 && own_twice(3) == 6 ? 0 : 1;
}
