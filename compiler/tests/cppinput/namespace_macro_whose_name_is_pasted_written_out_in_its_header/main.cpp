#include "lib.h"

int main()
{
    lib::Counter counter;
    counter.value = 21;
    lib::lib_abi_v3_11::Counter named;
    named.value = 1;
    return counter.doubled() == 42 && lib::counted(named) == 2 ? 0 : 1;
}
