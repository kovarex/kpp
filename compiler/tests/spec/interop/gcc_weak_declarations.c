#include "gcc_weak_declarations.h"

int present(int x) { return x * 10; }
int presentCount = 7;
int replaced(void) { return 10; }
int kept(void);
int callKept(void) { return kept() + 100; }
int fromHeader(int x) { return x + 20; }
int headerCount = 3;
