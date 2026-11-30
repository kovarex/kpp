/* A header that includes level.h, which main.c includes before it: C skips that #include in main.c, where LEVEL
   keeps main.c's 0, and the converter's preprocessing of the header alone has level.h's 1. The converter preprocesses
   it again at main.c's #include, as C does there; its lines use LEVEL nowhere, so its one conversion is main.c's
   too. */
#ifndef USER_H
#define USER_H
#include "level.h"

int user_value(void);
#endif
