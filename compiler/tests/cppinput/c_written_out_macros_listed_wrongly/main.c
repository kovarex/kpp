#include "pick.h"

/* OWN two ways in one file */
#define OWN(x) (x)
#undef OWN
#define OWN(x) ((x) * 2)

int main(void)
{
    return PICK(0) + OWN(1) == 4 ? 0 : 1;
}
