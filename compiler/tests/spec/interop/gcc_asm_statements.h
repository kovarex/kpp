/* For interop/gcc_asm_statements.kpp: inline functions whose bodies are GCC's asm statements, as SDL3's headers and
   cpuid.h have them. */
static __inline unsigned specRotateLeft8(unsigned x)
{
  unsigned r;
  __asm__("roll $8, %0" : "=r"(r) : "0"(x));
  return r;
}

static __inline void specCountUp(int* counter)
{
  __asm__ __volatile__("incl %0" : "+m"(*counter) : : "cc");
}
