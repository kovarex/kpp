/* gcc_weak_declarations.kpp's */
extern int fromHeader(int x) __attribute__((weak));
extern __attribute__((__weak__)) int absentFromHeader(int x);
extern int headerCount __attribute__((weak));
extern __attribute__((weak)) int absentHeaderCount;
