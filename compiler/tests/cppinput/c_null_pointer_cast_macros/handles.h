#ifndef HANDLES_H
#define HANDLES_H

/* a handle is a pointer to a struct the library never defines, and its null one a cast of 0 to void* */
typedef struct thing_T *thing;
#define NULL_HANDLE ((void*)0)
#define NO_THING ( (void *) 0 )

#endif
